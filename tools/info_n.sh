#!/bin/zsh
# usage: info_n.sh <presses> [info|dump] [wait_s]
# Relaunches the app, runs Read Card Info or Dump Card from the menu n times
# and prints the first fields of last.txt each time. Real card on the Flipper.
cd ~/dev/LegicFAP
OP=${2:-info}
WAIT=${3:-2}
PORT=$(readlink -f /dev/serial/by-id/usb-Flipper*)
PY=~/.ufbt/toolchain/x86_64-linux/bin/python3.11
$PY tools/flipper_cli.py $PORT "input send back short" "sleep:0.3" "input send back short" "sleep:1" >/dev/null 2>&1
PATH=$PATH:~/.local/bin ufbt launch >/dev/null 2>&1
sleep 1

# Menu: Read Card Info, Dump Card, Saved Cards, Diagnostics. Cursor starts at the top.
[[ $OP == dump ]] && $PY tools/flipper_cli.py $PORT "input send down short" >/dev/null 2>&1

for i in $(seq $1); do
  $PY tools/flipper_cli.py $PORT "input send ok short" "sleep:$WAIT" "input send back short" "sleep:0.3" \
    "storage read /ext/legic/last.txt" | grep -E "^(info|dump)" | sed -E "s/ raw [0-9A-F]+//; s/ edges( [0-9]+)+//" | cut -c1-120
done
