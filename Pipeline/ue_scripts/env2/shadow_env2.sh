#!/bin/bash
# ENV2 private shadow project (compile + run python with my C++ helpers while the real module DLL is locked by other UE procs).
#   shadow_veg2.sh build            -> rsync Source/Config/uproject, junction Content, Build.bat
#   shadow_veg2.sh py <script.py> [timeout] -> run python on the shadow (GPU, offscreen) ; log to ~/.cache/ue_env2/logs/shadow_<script>.log
# Content is a JUNCTION to the real Content: NEVER rm -rf inside it (remove the junction with cmd /c rmdir only).
SRC=/mnt/c/Users/confido_employee/BallisticRangeUE
DST=/mnt/c/Users/confido_employee/ue_shadow_env2/BallisticRangeUE
WDST='C:\Users\confido_employee\ue_shadow_env2\BallisticRangeUE'
case $1 in
  build)
    mkdir -p "$DST"
    rsync -a --delete "$SRC/Source/" "$DST/Source/"
    rsync -a --delete "$SRC/Config/" "$DST/Config/"
    cp "$SRC/BallisticRangeUE.uproject" "$DST/"
    # ENV2 shadow-only config: editor grass maps (no runtime generation), optional Nanite Foliage test (SHADOW_NANITE_FOLIAGE=1)
    rm -f "$DST/Config/DefaultDeviceProfiles.ini"
    if [ "${SHADOW_NANITE_FOLIAGE:-0}" = 1 ]; then
      sed -i 's#^\[/Script/Engine.RendererSettings\]#[/Script/Engine.RendererSettings]\nr.Nanite.Foliage=1#' "$DST/Config/DefaultEngine.ini"
    fi
    if [ ! -e "$DST/Content" ]; then
      cmd.exe /c mklink /J "$WDST\\Content" "C:\\Users\\confido_employee\\BallisticRangeUE\\Content" < /dev/null
    fi
    BAT=/mnt/c/Users/confido_employee/ue_shadow_env2/build.bat
    printf '@echo off\r\ncd /d %s\r\ncall "C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Build\\BatchFiles\\Build.bat" BallisticRangeUEEditor Win64 Development -Project="%s\\BallisticRangeUE.uproject" -WaitMutex -NoHotReloadFromIDE\r\n' "$WDST" "$WDST" > "$BAT"
    cd /mnt/c/Users/confido_employee/ue_shadow_env2
    timeout 2400 cmd.exe /c build.bat < /dev/null
    ;;
  py)
    SCRIPT=$(wslpath -w "$(realpath "$2")"); T=${3:-1800}
    BAT=/mnt/c/Users/confido_employee/ue_shadow_env2/run_$$.bat
    printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor-Cmd.exe" "%s\\BallisticRangeUE.uproject" -run=pythonscript -script="%s" -unattended -AllowCommandletRendering -RenderOffScreen -NoSound -nosplash -stdout -FullStdOutLogOutput\r\n' "$WDST" "$SCRIPT" > $BAT
    cd /mnt/c/Users/confido_employee/ue_shadow_env2
    rc=0; flock -s /tmp/ue.lock timeout $T cmd.exe /c run_$$.bat < /dev/null > ~/.cache/ue_env2/logs/shadow_$(basename $2 .py).log 2>&1 || rc=$?
    rm -f $BAT; echo "rc=$rc"
    ;;
esac
