# Status

Build and host tests pass. Against the Proxmark sim: handshake reliable,
Info 2/8, one full Dump byte-identical to the Proxmark reference
(`hf-legic-7919687D-dump.bin`). Not yet tried on the real card.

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

## Open: weak first '1' after silence

`/ext/legic/bins.txt` (5us edge bins of the type reply) shows the
demodulator start after a '0' varies from ~5us to ~60us, sometimes no
signal for a whole slot. Gives partial slot counts (11-17 vs ~38).

Next:
1. Rerun Diag (filter / AM demod variants, now applied) and compare onsets.
2. Try receiver gain (RX_CONF3/4), `lf_en`, and squelch/AGC in transparent mode.
3. Check coupling: Flipper position on the PM3 antenna changes signal level.
4. Then the real card.

## Run

```
make -C tests
ufbt && ufbt launch                         # close the app on the Flipper first
python3 tools/pm3_sim_repeat.py left 8      # Info x8 against the sim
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
