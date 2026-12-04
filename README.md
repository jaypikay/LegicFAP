# LEGIC Prime for Flipper Zero

Reader app for Momentum firmware. Info and dump. **Experimental: RF driver untested on hardware.**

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

Place card, press **Info** (left) or **Dump** (right). Dumps go to `/ext/legic/<UID>.bin`.

**Diag** (center): one handshake per receiver variant (`St25RxCfg` in `hw/legic_st25.h`), shown full-screen (Back returns). Each line: variant, chip interrupt flags, start-of-receive offset in us (`r-` = none), FIFO bits, raw type bits (`19` expected with IV 01). Flags: `08` TX end, `20` RX start, `10` RX end, `4000` no response. Full report with FIFO bytes: `/ext/legic/diag.txt`, readable with `ufbt cli` then `storage read /ext/legic/diag.txt`.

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
