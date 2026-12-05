# Tools

- `flipper_cli.py <port> <cmd>...`: send Flipper CLI commands, `sleep:<s>` pauses.
  Needs pyserial. Free the port first (no `ufbt cli` open). Port:
  `readlink -f /dev/serial/by-id/usb-Flipper*`.
  Python with pyserial: `~/.ufbt/toolchain/x86_64-linux/bin/python3.11`.

  ```
  flipper_cli.py $PORT "input send left short" "sleep:2.5" "storage read /ext/legic/last.txt"
  ```
  Buttons: left=Info, center(ok)=Diag, right=Dump, back=exit.

- `decode_read_reply.c`: decodes a raw 12-slot read reply with the core PRNG/CRC.
  `gcc -I core tools/decode_read_reply.c core/legic_prng.c core/legic_crc.c`

- `pm3_sim_info.py`: starts `hf legic sim` through `pm3`, relaunches the app,
  presses Info, prints `last.txt` and `hf legic list`. Needs pexpect and both
  serial ports free. Run with the system `python3`.

- `info_n.sh <n> [info|dump] [wait_s]`: relaunches the app and runs Read Card
  Info or Dump Card from the menu n times, printing
  `last.txt` each time. For the real card on the Flipper (no Proxmark).
- `keystream_offset.c`: brute-forces the card-side keystream offset that
  explains a wrong read reply. Real card and sim both gave DE7 = +1 step.
