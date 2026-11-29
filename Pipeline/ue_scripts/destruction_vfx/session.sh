#!/bin/bash
# W2 VFX: offscreen -game session on the VFX shadow, driven live with br-live (Saved/BRLive inbox).
#   session.sh start [ResX ResY]   -> starts (background, heavy.sh), waits until the world is ready; prints the PID file
#   session.sh cmd "<console cmd>" ...  -> br-live to the running session
#   session.sh stop                -> quit (and kill my own PID if it does not exit)
P=/mnt/c/Users/confido_employee/ue_shadow_dest_vfx/BallisticRangeUE
LOG=$P/Saved/Logs/vfx_session.log
case "$1" in
start)
  RX=${2:-1280}; RY=${3:-720}
  rm -f "$LOG"; rm -rf "$P/Saved/BRLive"
  cd /mnt/c/Users/confido_employee/ue_shadow_dest_vfx
  printf '@echo off\r\n"C:\\Program Files\\Epic Games\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor.exe" "C:\\Users\\confido_employee\\ue_shadow_dest_vfx\\BallisticRangeUE\\BallisticRangeUE.uproject" /Game/Maps/Range_Main -game -RenderOffScreen -unattended -NoSound -nosplash -windowed -ResX=%s -ResY=%s -log=vfx_session.log %s\r\n' "$RX" "$RY" "$EXTRA" > run_vfx_session.bat
  nohup ~/.cache/ue_destruction/heavy.sh ${SESSION_TIMEOUT:-2400} cmd.exe /c run_vfx_session.bat > /mnt/c/Users/confido_employee/ue_shadow_dest_vfx/session_heavy.out 2>&1 &
  for i in $(seq 1 600); do grep -q 'layout:\|world ready\|BRSpawn.*ready' "$LOG" 2>/dev/null && break; grep -q "Fatal error\|Critical error" "$LOG" 2>/dev/null && { echo CRASH; break; }; sleep 2; done
  echo "ready after ~$((i*2)) s"; grep -E 'BRVFX|Fatal|Error: .*BRV' "$LOG" | sed 's/^\[[^]]*\]\[[^]]*\]//' | head ;;
cmd)
  shift; ~/tools/bin/br-live --project $P "$@" ;;
stop)
  ~/tools/bin/br-live --project $P "quit" >/dev/null 2>&1
  for i in $(seq 1 30); do powershell.exe -NoProfile -c "(Get-CimInstance Win32_Process -Filter \"Name='UnrealEditor.exe'\" | Where-Object { \$_.CommandLine -like '*ue_shadow_dest_vfx*' }).ProcessId" 2>/dev/null | tr -d '\r' | grep -q . || { echo stopped; exit 0; }; sleep 2; done
  for pid in $(powershell.exe -NoProfile -c "(Get-CimInstance Win32_Process -Filter \"Name='UnrealEditor.exe'\" | Where-Object { \$_.CommandLine -like '*ue_shadow_dest_vfx*' }).ProcessId" | tr -d '\r'); do taskkill.exe /PID $pid /F; done ;;
esac
