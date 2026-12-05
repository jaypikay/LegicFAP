#!/bin/zsh
# usage: info_n.sh <presses>  -- relaunch app, press Info n times, print status words
cd ~/dev/LegicFAP
PORT=$(readlink -f /dev/serial/by-id/usb-Flipper*); PY=~/.ufbt/toolchain/x86_64-linux/bin/python3.11
$PY tools/flipper_cli.py $PORT "input send back short" "sleep:0.3" "input send back short" "sleep:1" >/dev/null 2>&1
PATH=$PATH:~/.local/bin ufbt launch >/dev/null 2>&1
sleep 1
for i in $(seq $1); do
  $PY tools/flipper_cli.py $PORT "input send left short" "sleep:2" "storage read /ext/legic/last.txt" | grep -E "^info" | cut -c1-60
done
