# LEGIC Prime for Flipper Zero

Reads, dumps and **simulates** LEGIC Prime cards on Momentum firmware.
**Experimental:**
- Reading: tested on two MIM256 cards, dumps byte-identical to their
  Proxmark dumps. Write untested.
- Simulation: the Proxmark correctly reads a simulated card, but stopping
  a simulation has hung the device during development (see `STATUS.md`
  before relying on it).

Protocol derived from [Proxmark3](https://github.com/RfidResearchGroup/proxmark3) (GPLv3).

## Layout

```
legic_app.c   UI
legic_svc.c   service: reader ops, simulation, SD storage
core/         protocol: PRNG, CRC, reader (legic_rf) and tag (legic_tag)
              state machines, tag hardware interface (legic_tag_hw)
hw/           ST25R3916 driver: reader and listener (simulation) modes
tests/        host tests with mock card and tag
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
  Dump Card         reads all bytes, saves /ext/legic/LEGIC_PRIME_<MIM>_<UID>.nfc, shows hex
  Saved Cards       lists saved dumps, opens one: View (hex dump and info)
                    or Simulate
  Diagnostics       receiver test, see below
```

Results are scrollable (Up/Down). Back returns to the previous screen.
Hold the card flat on the back of the Flipper.

**Saved Cards > Simulate**: the Flipper answers a reader as the saved card
would (tested against a Proxmark running `hf legic info`/`hf legic dump`).
Shows a "Simulating..." screen; press Back to stop. **Before relying on
this**, read the simulation section of `STATUS.md`: stopping a simulation
has hung the device during development.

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

A Flipper dump (`/ext/legic/LEGIC_PRIME_MIM256_7919687D.nfc`) must carry the reference bytes: `grep ^Block *.nfc | cut -d: -f2 | xxd -r -p | cmp - hf-legic-7919687D-dump.bin`.

Flipper as card (Saved Cards > Simulate a saved dump), Proxmark as reader:

```
hf legic info
hf legic dump -f /tmp/sim
```

`sim.bin` must equal the reference dump of the same card. See `STATUS.md`
for the simulation stop/hang issue before testing Simulate unattended.
