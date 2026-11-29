#!/usr/bin/env bash
# Builds tests/BallisticsTest.exe with MSVC (Visual Studio 2022) from WSL and runs it.
# Usage: ./build_test.sh [quick=1] [reps=N]        exit code = the test's (0 = all checks pass)
# Env:   BR_REF_JSON  reference data (default: tests/ballistics_ref.json, a copy of the Godot project's file)
#        VSDIR        Visual Studio install dir (default: VS 2022 Community)
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
case "$HERE" in
  /mnt/[a-z]/*) ;;
  *) echo "build_test.sh: must live on a Windows drive (/mnt/<drive>/...) so cl.exe can see it" >&2; exit 2 ;;
esac

VSDIR="${VSDIR:-C:\\Program Files\\Microsoft Visual Studio\\2022\\Community}"
REF="${BR_REF_JSON:-$HERE/tests/ballistics_ref.json}"
BUILD="$HERE/tests/build"
mkdir -p "$BUILD"

WIN_HERE="$(wslpath -w "$HERE")"
WIN_BUILD="$(wslpath -w "$BUILD")"
WIN_REF="$(wslpath -w "$REF")"

# cmd.exe quoting from bash is fragile; write a batch file and run that from the build dir.
cat > "$BUILD/build.bat" <<EOF
@echo off
call "$VSDIR\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul || exit /b 2
cl /nologo /std:c++17 /O2 /EHsc /W4 /WX /permissive- /utf-8 /DNOMINMAX ^
   /Fo"$WIN_BUILD\\\\" /Fe"$WIN_BUILD\\BallisticsTest.exe" ^
   "$WIN_HERE\\Ballistics.cpp" "$WIN_HERE\\GunData.cpp" "$WIN_HERE\\tests\\BallisticsTest.cpp" || exit /b 3
EOF
sed -i 's/$/\r/' "$BUILD/build.bat"

cd "$BUILD"
echo "== building (MSVC, /std:c++17 /O2 /EHsc /W4 /WX)"
cmd.exe /c build.bat
echo "== running"
set +e
./BallisticsTest.exe "$WIN_REF" "$@"   # WSL interop runs the .exe directly; args pass unmangled
rc=$?
set -e
echo "== exit code $rc"
exit $rc
