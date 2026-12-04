# Status

Pausing. Build and host tests pass. Hardware: handshake works, reads do not.

## Works (verified on Flipper + Proxmark sim)

- Tx: frame streamed from ST25R3916 FIFO (stx_848). Sim decodes every IV.
- Handshake: IV, type reply, ACK. Type `1D` decoded.
- First read after the ACK (reads 1 in `last.txt`).
- Rx: transparent mode, SCLK driven high, count MISO edges per 100us slot,
  threshold 24. Verified: raw `5DF` decodes to UID byte 79 with valid CRC.
- Needed: leave HAL low-power mode (`low_power_mode_stop`), AGC/squelch off,
  stream mode 212 kHz, FIELD_SETTLE_MS 30.
- IRQ pin never toggles; chip FIFO rx loses slots (dead time between bursts).

## Open: second read gets silence

Info stops after read 1 (`last.txt`: `reads 1 ... raw 000 edges 0`).
The sim sends nothing. Hypothesis (from `armsrc/legicrfsim.c` rx_frame):
after its reply the sim advances its keystream once per 99us window until
our next pause. 3 advances are expected for our 220us gap. Our gap =
220 + tx lateness (35us when stable, 70+ when the app is preempted)
+ chip tx latency (unknown). If it exceeds ~297us the sim desyncs, decodes
a bad cmd, and stays silent if bit 0 is 0 ("write header").

Sweep of `RWD_TRIM_US` (gap shortened after a card reply) 0/40/80/120:
no improvement (`reads` 1,0,0,0). So the gap theory is unproven.

Next steps:
1. Check whether trim 0 reliably gives reads 1; inspect the sim side:
   `hf legic list` after one Info, look at the 2nd reader frame (len, bits).
   If the sim sees a 9-bit frame, compare it to the expected cmd.
2. Verify the reader keystream after rx: core does `forward(1)` after a good
   read, `forward(2)` before the next tx (mirrors Proxmark reader).
3. Measure tx start vs frame end on a scope or Proxmark `hf sniff`.
4. Reduce prep after rx: `leave_transparent` + CLEAR_FIFO + write_fifo happen
   inside the 220us gap. Idea: skip STOP, preload FIFO before rx.
5. Test against the real card once the sim works. Dumps are in
   `/home/jpk/workspace/nfc/dumps/` (reference `hf-legic-7919687D-dump.bin`).

## Run

```
make -C tests                      # host tests incl. reference dump
ufbt                               # build, dist/legic_prime.fap
ufbt launch                        # close the app on the Flipper first
hf legic sim -f /home/jpk/workspace/nfc/dumps/hf-legic-7919687D-dump.bin --256   # Proxmark
```

On the Flipper: left=Info, center=Diag, right=Dump. Logs on SD:
`/ext/legic/last.txt` (last info/dump), `/ext/legic/diag.txt` (Diag),
`/ext/legic/<UID>.bin` (dump). See `tools/`.

## Lessons

- Diag, edges per slot: `1` ~41-116, `0` 0-11.
- Every other connect against the sim fails while it restarts its session.
- Check claims against the source before asserting (two wrong guesses this
  session: slot drift, and the `last_end` placement).
- `legic_burst_slots` (core) is unused by the driver now. Remove if the
  transparent rx stays.
