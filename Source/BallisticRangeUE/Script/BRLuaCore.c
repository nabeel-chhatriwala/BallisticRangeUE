/* BRLuaCore.c (ASK) — compiles the vendored Lua 5.4.9 core into the game module as ONE C translation unit
 * (same technique as Lua's own onelua.c). UBT compiles .c files as C (/TC, /W0, no PCH); the vendored folder itself is
 * skipped by UBT (ThirdParty/.ubtignore).
 *
 * Only the sandbox-safe standard libraries are compiled: base, coroutine, math, string, table, utf8.
 * NOT compiled (so they cannot be reached even by mistake): io (liolib), os (loslib), package / require (loadlib),
 * debug (ldblib), linit (luaL_openlibs). Script/BRScriptSubsystem.cpp opens the libraries one by one and then removes
 * dofile / loadfile / string.dump and wraps load (text only).
 */
#if defined(_MSC_VER)
/* UBT promotes some warnings to errors even at /W0 (e.g. C4702 unreachable code); Lua is clean upstream C. */
#pragma warning(disable: 4702 4701 4703 4456 4457 4458 4459 4668 4244 4267 4310 4324 4334 4146 4996 4706 4127 4100 4505)
#endif

#define LUA_CORE
#define LUA_LIB

/* internal functions / data are file-local (onelua.c) */
#define LUAI_FUNC	static
#define LUAI_DDEC(def)	/* empty */
#define LUAI_DDEF	static

#include "ThirdParty/lua-5.4.9/src/lprefix.h"

#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <float.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <setjmp.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ThirdParty/lua-5.4.9/src/luaconf.h"

/* core */
#include "ThirdParty/lua-5.4.9/src/lzio.c"
#include "ThirdParty/lua-5.4.9/src/lctype.c"
#include "ThirdParty/lua-5.4.9/src/lopcodes.c"
#include "ThirdParty/lua-5.4.9/src/lmem.c"
#include "ThirdParty/lua-5.4.9/src/lundump.c"
#include "ThirdParty/lua-5.4.9/src/ldump.c"
#include "ThirdParty/lua-5.4.9/src/lstate.c"
#include "ThirdParty/lua-5.4.9/src/lgc.c"
#include "ThirdParty/lua-5.4.9/src/llex.c"
#include "ThirdParty/lua-5.4.9/src/lcode.c"
#include "ThirdParty/lua-5.4.9/src/lparser.c"
#include "ThirdParty/lua-5.4.9/src/ldebug.c"
#include "ThirdParty/lua-5.4.9/src/lfunc.c"
#include "ThirdParty/lua-5.4.9/src/lobject.c"
#include "ThirdParty/lua-5.4.9/src/ltm.c"
#include "ThirdParty/lua-5.4.9/src/lstring.c"
#include "ThirdParty/lua-5.4.9/src/ltable.c"
#include "ThirdParty/lua-5.4.9/src/ldo.c"
#include "ThirdParty/lua-5.4.9/src/lvm.c"
#include "ThirdParty/lua-5.4.9/src/lapi.c"

/* auxiliary library */
#include "ThirdParty/lua-5.4.9/src/lauxlib.c"

/* safe standard libraries only */
#include "ThirdParty/lua-5.4.9/src/lbaselib.c"
#include "ThirdParty/lua-5.4.9/src/lcorolib.c"
#include "ThirdParty/lua-5.4.9/src/lmathlib.c"
#include "ThirdParty/lua-5.4.9/src/lstrlib.c"
#include "ThirdParty/lua-5.4.9/src/ltablib.c"
#include "ThirdParty/lua-5.4.9/src/lutf8lib.c"
