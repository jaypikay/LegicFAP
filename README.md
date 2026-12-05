# LEGIC Prime for Flipper Zero

Reader app for Momentum firmware. Info and dump. **Experimental:** tested on one MIM256 card (Info and Dump match the Proxmark); write untested.

Protocol derived from [Proxmark3](https://github.com/RfidResearchGroup/proxmark3) (GPLv3).

## Layout

```
legic_app.c   UI
legic_svc.c   reader service (SD storage)
core/         protocol: PRNG, CRC, handshake, read/write
hw/           ST25R3916 driver
tests/        host tests with mock card
```

## Build

Requires [uv](https://docs.astral.sh/uv/) or pipx.

```sh
uv tool install ufbt
ufbt update --index-url=https://up.momentum-fw.dev/firmware/directory.json --channel=release
ufbt
```

Output: `dist/legic_prime.fap`

## Install

USB-connected Flipper, run directly:

```sh
ufbt launch
```

Or copy manually:

```sh
cp dist/legic_prime.fap <SD>/apps/NFC/
```

## Use

```
LEGIC Prime
> Read Card Info    type, size, UID, checksum
  Dump Card         reads all bytes, saves /ext/legic/<UID>.bin, shows hex
  Saved Cards       lists saved dumps, opens one as hex
  Diagnostics       receiver test, see below
```

Results are scrollable (Up/Down). Back returns to the previous screen.
Hold the card flat on the back of the Flipper.

**Diagnostics**: for each receiver variant (`St25RxVar` in `hw/legic_st25.h`),
three handshakes. Line: `<variant> <ok>/<runs>` and, per run, when the
subcarrier first shows in slots 0 and 3 (us after the slot start, `-` = never).
Saved to `/ext/legic/diag.txt` (`ufbt cli`, then `storage read /ext/legic/diag.txt`).

## Test

Host only, no Flipper needed:

```sh
make -C tests
make -C tests DUMPS="path/to/*.bin"   # custom 256-byte dumps
```

Defaults: `DUMP_DIR=/home/jpk/workspace/nfc/dumps`, reference `REF_DUMP=$(DUMP_DIR)/hf-legic-7919687D-dump.bin` (MIM256, UID 7919687D). The reference must match on info and dump.

## Hardware check

Proxmark as card, Flipper as reader:

```
hf legic sim -f /home/jpk/workspace/nfc/dumps/hf-legic-7919687D-dump.bin --256
hf legic list
```

A Flipper dump (`/ext/legic/7919687D.bin`) must equal the reference: `cmp 7919687D.bin hf-legic-7919687D-dump.bin`.
