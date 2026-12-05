# Tools

- `flipper_cli.py <port> <cmd>...`: send Flipper CLI commands, `sleep:<s>` pauses.
  Needs pyserial. Free the port first (no `ufbt cli` open). Port:
  `readlink -f /dev/serial/by-id/usb-Flipper*`.
  Python with pyserial: `~/.ufbt/toolchain/x86_64-linux/bin/python3.11`.

  ```
  flipper_cli.py $PORT "input send down short" "input send ok short" "sleep:2" "storage read /ext/legic/last.txt"
  ```
  Menu is Up/Down/Ok/Back; it has no fixed left/right shortcuts since the
  UI became a scrollable menu (Read Card Info, Dump Card, Saved Cards,
  Diagnostics).

- `flipper_menu.sh <item index> [wait_s]`: relaunches the app and selects the
  main menu item at that position (0 = Read Card Info, 1 = Dump Card,
  2 = Saved Cards, 3 = Diagnostics).

- `info_n.sh <n> [info|dump] [wait_s]`: relaunches the app and runs Read Card
  Info or Dump Card from the menu n times, printing `last.txt` each time.
  For the real card on the Flipper (no Proxmark).

- `decode_read_reply.c`: decodes a raw 12-slot read reply with the core PRNG/CRC.
  `gcc -I core tools/decode_read_reply.c core/legic_prng.c core/legic_crc.c`
- `keystream_offset.c`: brute-forces the card-side keystream offset that
  explains a wrong read reply. Real card and sim both gave DE7 = +1 step.

- `pm3_cmds.py "<cmd>" ["<cmd>" ...]`: runs commands through the interactive
  `pm3` client and prints their output (`sleep:<s>` pauses). Needs pexpect
  and the Proxmark port free (no other `pm3` client open). Run with the
  system `python3`.
- `pm3_sim_info.py`: starts `hf legic sim` through `pm3`, relaunches the app,
  presses Info (old dialog UI), prints `last.txt` and `hf legic list`.
  Superseded by `flipper_menu.sh` + `pm3_cmds.py` for the current menu; kept
  for reference.
- `pm3_sim_repeat.py <left|right> <n> [wait_s] [--trace]`: repeats Info/Dump
  against the Proxmark sim n times (old dialog UI, see above).

## Simulation (Flipper as card, Proxmark as reader)

```sh
cd ~/dev/LegicFAP
PORT=$(readlink -f /dev/serial/by-id/usb-Flipper*)
PY=~/.ufbt/toolchain/x86_64-linux/bin/python3.11
$PY tools/flipper_cli.py $PORT "input send back short" "sleep:0.3" "input send back short" "sleep:1"
PATH=$PATH:~/.local/bin ufbt launch; sleep 1
# Down x2 to Saved Cards, Ok to open it, Ok on the first saved entry (its
# action menu), Down to Simulate, Ok. Check against the current menu order.
$PY tools/flipper_cli.py $PORT \
  "input send down short" "sleep:0.3" \
  "input send down short" "sleep:0.3" \
  "input send ok short"   "sleep:0.5" \
  "input send ok short"   "sleep:0.5" \
  "input send down short" "sleep:0.3" \
  "input send ok short"   "sleep:1"

python3 tools/pm3_cmds.py "hf legic info" "hf legic dump -f /tmp/sim"
```

`flipper_menu.sh` only reaches the main menu (one Down count, one Ok), not
into Saved Cards' action submenu, so it cannot drive this by itself.
