#!/bin/zsh
# usage: info_n.sh <presses> [left|right] [wait_s]
# Relaunches the app, presses Info (left) or Dump (right) n times and prints
# the first fields of last.txt each time. For the real card on the Flipper.
cd ~/dev/LegicFAP
KEY=${2:-left}
WAIT=${3:-2}
PORT=$(readlink -f /dev/serial/by-id/usb-Flipper*)
PY=~/.ufbt/toolchain/x86_64-linux/bin/python3.11
$PY tools/flipper_cli.py $PORT "input send back short" "sleep:0.3" "input send back short" "sleep:1" >/dev/null 2>&1
PATH=$PATH:~/.local/bin ufbt launch >/dev/null 2>&1
sleep 1
for i in $(seq $1); do
  $PY tools/flipper_cli.py $PORT "input send $KEY short" "sleep:$WAIT" "storage read /ext/legic/last.txt" \
    | grep -E "^(info|dump)" | cut -c1-44
done
