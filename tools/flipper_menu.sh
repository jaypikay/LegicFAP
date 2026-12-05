#!/bin/zsh
# usage: flipper_menu.sh <item index> [wait_s]
# Relaunches the app and selects the menu item at that position (0 = first).
cd ~/dev/LegicFAP
PORT=$(readlink -f /dev/serial/by-id/usb-Flipper*)
PY=~/.ufbt/toolchain/x86_64-linux/bin/python3.11
$PY tools/flipper_cli.py $PORT "input send back short" "sleep:0.3" "input send back short" "sleep:1" >/dev/null 2>&1
PATH=$PATH:~/.local/bin ufbt launch >/dev/null 2>&1
sleep 1
CMDS=()
for i in $(seq ${1:-0}); do CMDS+=("input send down short"); done
$PY tools/flipper_cli.py $PORT $CMDS "input send ok short" "sleep:${2:-0.3}" >/dev/null 2>&1
