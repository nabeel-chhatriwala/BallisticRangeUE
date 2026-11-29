// MiniJson.h — a tiny strict JSON reader for the ballistics test (RFC 8259 values; no comments, no trailing commas).
// Numbers are parsed with std::from_chars, which is correctly rounded, so doubles round-trip exactly.
#pragma once

#include <charconv>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace MiniJson
{

class Value
{
public:
	enum class Type { Null, Bool, Number, String, Array, Object };

	Type type() const { return type_; }
	bool IsNull() const { return type_ == Type::Null; }
	bool IsNumber() const { return type_ == Type::Number; }
	bool IsString() const { return type_ == Type::String; }
	bool IsArray() const { return type_ == Type::Array; }
	bool IsObject() const { return type_ == Type::Object; }

	double Num() const { Expect(Type::Number, "number"); return num_; }
	bool Bool() const { Expect(Type::Bool, "bool"); return bool_; }
	const std::string& Str() const { Expect(Type::String, "string"); return str_; }
	const std::vector<Value>& Arr() const { Expect(Type::Array, "array"); return arr_; }
	const std::vector<std::pair<std::string, Value>>& Obj() const { Expect(Type::Object, "object"); return obj_; }

	std::size_t size() const { return type_ == Type::Array ? arr_.size() : Obj().size(); }
	const Value& operator[](std::size_t i) const { return Arr().at(i); }
	const Value* Find(std::string_view key) const
	{
		for (const auto& kv : Obj())
			if (kv.first == key)
				return &kv.second;
		return nullptr;
	}
	const Value& operator[](std::string_view key) const
	{
		const Value* v = Find(key);
		if (!v)
			throw std::runtime_error("JSON: missing key '" + std::string(key) + "'");
		return *v;
	}

private:
	friend class Parser;
	void Expect(Type t, const char* what) const
	{
		if (type_ != t)
			throw std::runtime_error(std::string("JSON: value is not a ") + what);
	}

	Type type_ = Type::Null;
	bool bool_ = false;
	double num_ = 0.0;
	std::string str_;
	std::vector<Value> arr_;
	std::vector<std::pair<std::string, Value>> obj_;
};

class Parser
{
public:
	static Value Parse(std::string_view text)
	{
		Parser p(text);
		Value v = p.ParseValue(0);
		p.SkipWs();
		if (p.i_ != p.s_.size())
			p.Fail("trailing characters");
		return v;
	}

private:
	explicit Parser(std::string_view s) : s_(s) {}

	[[noreturn]] void Fail(const char* msg) const
	{
		throw std::runtime_error("JSON parse error at byte " + std::to_string(i_) + ": " + msg);
	}
	void SkipWs()
	{
		while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\t' || s_[i_] == '\n' || s_[i_] == '\r'))
			++i_;
	}
	char Peek()
	{
		SkipWs();
		if (i_ >= s_.size())
			Fail("unexpected end of input");
		return s_[i_];
	}
	void Literal(std::string_view lit)
	{
		if (s_.substr(i_, lit.size()) != lit)
			Fail("invalid literal");
		i_ += lit.size();
	}

	Value ParseValue(int depth)
	{
		if (depth > 256)
			Fail("nesting too deep");
		Value v;
		const char c = Peek();
		if (c == '{')
		{
			v.type_ = Value::Type::Object;
			++i_;
			if (Peek() == '}') { ++i_; return v; }
			for (;;)
			{
				if (Peek() != '"')
					Fail("expected object key");
				std::string key = ParseString();
				if (Peek() != ':')
					Fail("expected ':'");
				++i_;
				v.obj_.emplace_back(std::move(key), ParseValue(depth + 1));
				const char d = Peek();
				++i_;
				if (d == '}') break;
				if (d != ',') Fail("expected ',' or '}'");
			}
		}
		else if (c == '[')
		{
			v.type_ = Value::Type::Array;
			++i_;
			if (Peek() == ']') { ++i_; return v; }
			for (;;)
			{
				v.arr_.push_back(ParseValue(depth + 1));
				const char d = Peek();
				++i_;
				if (d == ']') break;
				if (d != ',') Fail("expected ',' or ']'");
			}
		}
		else if (c == '"')
		{
			v.type_ = Value::Type::String;
			v.str_ = ParseString();
		}
		else if (c == 't') { Literal("true"); v.type_ = Value::Type::Bool; v.bool_ = true; }
		else if (c == 'f') { Literal("false"); v.type_ = Value::Type::Bool; v.bool_ = false; }
		else if (c == 'n') { Literal("null"); }
		else
		{
			v.type_ = Value::Type::Number;
			const char* first = s_.data() + i_;
			const char* last = s_.data() + s_.size();
			if (*first == '+')
				Fail("invalid number");
			const auto r = std::from_chars(first, last, v.num_);
			if (r.ec != std::errc())
				Fail("invalid number");
			i_ += static_cast<std::size_t>(r.ptr - first);
		}
		return v;
	}

	unsigned Hex4()
	{
		if (i_ + 4 > s_.size())
			Fail("bad \\u escape");
		unsigned u = 0;
		for (int k = 0; k < 4; ++k)
		{
			const char h = s_[i_++];
			u <<= 4;
			if (h >= '0' && h <= '9') u |= unsigned(h - '0');
			else if (h >= 'a' && h <= 'f') u |= unsigned(h - 'a' + 10);
			else if (h >= 'A' && h <= 'F') u |= unsigned(h - 'A' + 10);
			else Fail("bad \\u escape");
		}
		return u;
	}

	static void AppendUtf8(std::string& out, unsigned cp)
	{
		if (cp < 0x80) out += char(cp);
		else if (cp < 0x800) { out += char(0xC0 | (cp >> 6)); out += char(0x80 | (cp & 0x3F)); }
		else if (cp < 0x10000) { out += char(0xE0 | (cp >> 12)); out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F)); }
		else { out += char(0xF0 | (cp >> 18)); out += char(0x80 | ((cp >> 12) & 0x3F)); out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F)); }
	}

	std::string ParseString()
	{
		++i_; // opening quote
		std::string out;
		for (;;)
		{
			if (i_ >= s_.size())
				Fail("unterminated string");
			const char c = s_[i_++];
			if (c == '"')
				return out;
			if (static_cast<unsigned char>(c) < 0x20)
				Fail("control character in string");
			if (c != '\\')
			{
				out += c;
				continue;
			}
			if (i_ >= s_.size())
				Fail("unterminated escape");
			const char e = s_[i_++];
			switch (e)
			{
			case '"': out += '"'; break;
			case '\\': out += '\\'; break;
			case '/': out += '/'; break;
			case 'b': out += '\b'; break;
			case 'f': out += '\f'; break;
			case 'n': out += '\n'; break;
			case 'r': out += '\r'; break;
			case 't': out += '\t'; break;
			case 'u':
			{
				unsigned cp = Hex4();
				if (cp >= 0xD800 && cp < 0xDC00 && i_ + 1 < s_.size() && s_[i_] == '\\' && s_[i_ + 1] == 'u')
				{
					i_ += 2;
					const unsigned lo = Hex4();
					if (lo < 0xDC00 || lo >= 0xE000)
						Fail("bad surrogate pair");
					cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
				}
				AppendUtf8(out, cp);
				break;
			}
			default: Fail("bad escape");
			}
		}
	}

	std::string_view s_;
	std::size_t i_ = 0;
};

inline Value Parse(std::string_view text) { return Parser::Parse(text); }

} // namespace MiniJson
