# Status

Works on two real MIM256 cards. Reference card (UID 7919687D): Info 8/8,
Dump 6/6, dump byte-identical to its Proxmark dump. Second card: Info OK,
Dump 3/3 after the field-off fix. Build and host tests pass.

Do not commit any data of the second card (UID, dumps, captures, logs).

Not done: write, MIM22/MIM1024 cards on hardware, other cards, UI polish.

## FAP or firmware?

FAP. The SDK exports everything used: ST25R3916 register/FIFO access, the
NFC SPI handle, low-power mode, GPIO interrupt control, critical sections.
No problem so far needed firmware internals. Firmware would only help for
an emulation mode or integration into the NFC app.

## Design (hardware path)

- Tx: core builds the pause waveform (`legic_wave`, fc/64 ticks = 4.72us,
  same as the sim), chip streams it from the FIFO (`stx_212`).
- Rx: transparent mode, SCLK high, MISO sampled into 5us edge bins.
  Core recovers the slot grid (`legic_bin_slots`): phase search, then
  majority per slot. Phase cached per reply length, read replies start
  from the type reply's phase.
- Interrupts masked while the field is on. Dump reconnects every 32 bytes.

## Fixed (with evidence)

- Chip left in HAL low-power mode (IRQ pin analog): every flag read 0.
- tx returned before the frame ended; rx cut the end pause (sim saw 8 bits).
- Gap after a card reply must be < ~297us or the sim's keystream advances
  once more and it decodes a different command (trace: READ 6 seen as 1).
  Causes: preemption (now masked), slow prep (now fc/64 ticks, LL pin modes).
- MOSI in transparent mode: high = pause. Held low the whole rx window.
- Diag receiver-variant sweep was broken (field-on reset the variant).
  Its results (all similar) are not valid. Rerun.

## Real card fixes (with evidence)

- Second read returned a clean but wrong reply (DE7). Brute force
  (`tools/keystream_offset.c`): the card's keystream was one step ahead,
  i.e. our command came too late. Cause: the decoder's full-capture level
  scan (~80us on 12 slots, measured with interrupts masked). Known phase now
  takes the level from its own grid: read decode 35us, 88-116us slack.
- First '1' after silence reads ~24 of 55 edges (ramp-up); '0' reads 0-3.
  Slots split at a quarter of the level, not half.
- Rare bad replies (1 per few hundred reads): Dump retries a 32-byte chunk
  up to 3 times.
- Second card failed every reconnect: it keeps its session through a short
  field gap. The field now stays off at least 50 ms between sessions.
- Recheck the reference card after the field-off change.

## Open

- Weak first '1' is still the main error source; more margin may need
  receiver tuning (Diag sweeps filter / AM demod variants, now applied).
- Write (`legic_write`) is untested on hardware.
- Info against the Proxmark sim was 2/8 before the decoder speedup; rerun.

## Run

```
make -C tests
ufbt && ufbt launch                         # close the app on the Flipper first
python3 tools/pm3_sim_repeat.py left 8      # Info x8 against the sim
tools/info_n.sh 8                           # Info x8, real card on the Flipper
tools/info_n.sh 3 dump 9                    # Dump x3, real card
python3 tools/pm3_sim_repeat.py right 1 8 --trace   # Dump + sim trace
```

Run long tool commands in the background (`nohup ... &`): killing the
pm3 client mid-sim leaves the Proxmark unresponsive until a new
interactive client connects.

Logs on the Flipper SD: `/ext/legic/last.txt` (status, reads, phase,
decode/leave us, per-tx slack/prep), `diag.txt`, `bins.txt`, `<UID>.bin`.

## Lessons

- Verify against the sim's source and trace before concluding. Wrong
  calls this project: pause polarity from timestamps, tick conversion,
  a `sed` that hit two places.
- Every claim about timing needs a measurement (slack, prep, decode).
