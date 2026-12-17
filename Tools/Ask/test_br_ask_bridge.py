"""Offline WSL checks. All requests, credentials and game commands use isolated fixtures."""
import importlib.machinery
import importlib.util
import json
import os
from pathlib import Path
import tempfile
import textwrap
import threading
import unittest
from unittest.mock import patch
import uuid

import br_ask_deepseek as ds

loader = importlib.machinery.SourceFileLoader("ask", str(Path(__file__).with_name("br-ask-bridge")))
bridge = importlib.util.module_from_spec(importlib.util.spec_from_loader(loader.name, loader))
loader.exec_module(bridge)


class AskTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.home = Path(tmp.name)
        self.project = self.home / "Test Project"
        self.data = self.project / "Config/BRData"
        self.data.mkdir(parents=True)
        self.cfg = self.data / "ask.json"
        self.cfg.write_text('{"model":"sonnet", "timeoutS":4}')
        self.auth = self.home / ".local/share/opencode/auth.json"
        self.auth.parent.mkdir(parents=True)
        self.auth.write_text(json.dumps({"refuseless": {"type": "api", "key": "offline-sentinel"}}))
        self.game = self.home / "tools/bin/br-game"
        self.game.parent.mkdir(parents=True)
        self.game.write_text('#!/bin/sh\n[ "$#" -eq 1 ] && printf "%s" "$1" > "$BR_PROJECT/command"\n')
        self.game.chmod(0o700)
        for context in [patch.multiple(bridge, HOME=str(self.home), STATE_DIR=str(self.home / "state")),
                        patch.multiple(ds, AUTH=self.auth, GAME=self.game)]:
            context.start()
            self.addCleanup(context.stop)
        self.app = bridge.Bridge(str(self.project), 0, False)
        self.app.claude = str(self.home / "fake-claude")
        self.app.auth = {"ok": False}
        self.sid = str(uuid.uuid4())
        self.ask = Path(self.app.ask)
        self.worker = self.home / "fake_worker.py"
        self.worker.write_text(textwrap.dedent("""
            import json, sys, pathlib
            messages = json.load(sys.stdin)
            if 'offline-sentinel' in str(messages): raise RuntimeError()
            print(json.dumps({'t':'done','ok':True,'text':str(len(messages))}))
        """))
        context = patch.object(ds, "__file__", str(self.worker))
        context.start()
        self.addCleanup(context.stop)

    def send(self, model=ds.CHOICE, rid="r1"):
        path = self.ask / (rid + ".req.json")
        path.write_text(json.dumps(dict(id=rid, session=self.sid, text="test", model=model)))
        self.app.run_request(str(path))
        return json.loads(self.app.events[rid][-1])

    def test_claude_defaults_and_exact_choices(self):
        self.app.auth = {"ok": True}
        for choice in bridge.MODEL_CHOICES[:-1]:
            with patch.object(self.app, "run_claude") as run:
                self.send(choice)
                model = run.call_args.args[3]
                self.assertEqual(model, "sonnet" if choice == "default" else choice)
                cmd = self.app.build_cmd(self.sid, False, model, "", "system.md")
                self.assertIn("--restricted", cmd)
                self.assertEqual(cmd[cmd.index("--model") + 1], model)
                self.assertIn("dontAsk", cmd)
                self.assertIn("--disallowedTools", cmd)

    def test_claude_subscription_guard(self):
        self.app.auth = {"ok": True}
        cli = Path(self.app.claude)
        cli.write_text("""#!/usr/bin/python3
import json, sys
sys.stdin.read()
print(json.dumps(dict(type="system", subtype="init", apiKeySource="user")))
""")
        cli.chmod(0o700)
        self.assertFalse(self.send("claude-haiku-5-5")["ok"])
        self.assertFalse(self.app.auth["ok"])
        self.assertTrue(self.app.auth["deepseek"])

    def test_deepseek_history_and_independent_auth(self):
        with patch.object(self.app, "check_auth", side_effect=AssertionError):
            self.assertEqual(self.send()["text"], "2")
            self.assertEqual(self.send(rid="r2")["text"], "4")
            self.sid = str(uuid.uuid4())
            self.assertEqual(self.send(rid="r3")["text"], "2")
        self.assertEqual(self.app.state, "ready")
        self.assertNotIn("offline-sentinel", Path(self.app.log_path).read_text())
        self.assertNotIn("offline-sentinel", (self.ask / "bridge.json").read_text())

    def test_bad_model(self):
        with patch("subprocess.Popen", side_effect=AssertionError):
            for invalid in ["--model", "refuseless/other", {}, None]:
                self.assertFalse(self.send(invalid)["ok"])

    def test_interrupt_and_timeout(self):
        self.worker.write_text("import sys,time\nsys.stdin.read()\ntime.sleep(20)\n")
        timer = threading.Timer(0.15, (self.ask / "r1.cancel").touch)
        timer.start()
        self.addCleanup(timer.cancel)
        self.assertEqual(self.send()["t"], "cancelled")
        self.cfg.write_text('{"timeoutS":0.08}')
        self.assertIn("longer", self.send(rid="r2")["text"])

    def test_restricted_data_tools(self):
        ds.action(self.data, "write_data", dict(path="Sub/foo.json", content='{"value":12}'))
        ds.action(self.data, "edit_data", dict(path="Sub/foo.json", old="12", new="13"))
        self.assertEqual(ds.action(self.data, "read_data", dict(path="Sub/foo.json")), '{"value":13}')
        (self.data / "link").symlink_to(self.home, target_is_directory=True)
        os.link(self.cfg, self.data / "linked.json")
        for path in ["../bad.json", "/bad.json", "link/bad.json", "linked.json", "ask.json", "ASK.JSON",
                     "ask.json.", "C:/bad.json", "ask.json:test.lua", "x\\test.json", "x.py"]:
            with self.subTest(path=path), self.assertRaises(ValueError):
                ds.action(self.data, "write_data", dict(path=path, content="{}"))
        with self.assertRaises(ValueError):
            ds.action(self.data, "edit_data", dict(path="Sub/foo.json", old="13", new="]"))
        self.assertEqual((self.data / "Sub/foo.json").read_text(), '{"value":13}')
        for cmd in ["--project /tmp", "exec test", "br.List | quit", "br.Spawn\nquit", "br.List;quit",
                    "br.LookAt 0 0 0", "lua.run ../bad.lua", "br.ask.New", "br.At 2 quit", "br.ui.Quit"]:
            with self.subTest(cmd=cmd), self.assertRaises(ValueError):
                ds.action(self.data, "game", dict(command=cmd))

    def test_pinned_provider_and_tool_roundtrip(self):
        function = {"name": "game", "arguments": json.dumps({"command": "br.List"})}
        first = {"tool_calls": [{"id": "123", "type": "function", "function": function}]}
        with patch.object(ds.http.client, "HTTPSConnection") as http, patch.object(ds, "emit") as emit:
            conn = http.return_value
            response = conn.getresponse.return_value
            response.status = 200
            response.read.side_effect = [json.dumps({"choices": [{"message": m}]}) for m in [first, {"content": "OK"}]]
            ds.work(str(self.project), [])
            http.assert_called_with("api.refuseless.com", timeout=150)
            self.assertEqual(conn.request.call_args.args[:2], ("POST", "/v1/chat/completions"))
            data = json.loads(conn.request.call_args.kwargs["body"])
            self.assertEqual(data["model"], "deepseek-v4.1-flash-abliterated")
            self.assertEqual(data["messages"][-1]["tool_call_id"], "123")
            self.assertNotIn("offline-sentinel", str(data))
            self.assertEqual((self.project / "command").read_text(), "br.List")
            self.assertEqual(emit.call_args.args[0]["text"], "OK")
            response.status = 302
            with self.assertRaises(ds.ProviderError):
                ds.complete([], "offline-sentinel")


if __name__ == "__main__":
    unittest.main()
