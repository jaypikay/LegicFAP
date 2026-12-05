# Status

Reading works on two real MIM256 cards. Reference card (UID 7919687D):
Info 8/8, Dump 6/6, dump byte-identical to its Proxmark dump. Second card:
Info OK, Dump 3/3 after the field-off fix. Build and host tests pass.

Simulation (`feature/card-simulation`, not yet merged): the Flipper
simulates a saved card and the Proxmark reads it correctly (`hf legic
info`, `hf legic dump` byte-identical to the reference, 5 operations in
one session). **Stopping a simulation (Back) has hung the device twice
during development; the suspected cause is fixed but not yet confirmed
on hardware.** Do not merge until a human confirms Back reliably stops
a simulation without a hang.

Do not commit any data of the second real card used while reading (UID,
dumps, captures, logs).

Not done: write, MIM22/MIM1024 cards (read or simulate), other cards, UI
polish.

## FAP or firmware?

FAP. The SDK exports everything used: ST25R3916 register/FIFO access, the
NFC SPI handle, low-power mode, GPIO interrupt control, critical sections,
listener/target mode. No problem so far needed firmware internals.
Firmware would only help for integration into the stock NFC app.

## Design (reading, hardware path)

- Tx: core builds the pause waveform (`legic_wave`, fc/64 ticks = 4.72us,
  same as the sim), chip streams it from the FIFO (`stx_212`).
- Rx: transparent mode, SCLK high, MISO sampled into 5us edge bins.
  Core recovers the slot grid (`legic_bin_slots`): phase search, then
  majority per slot. Phase cached per reply length, read replies start
  from the type reply's phase.
- Interrupts masked while the field is on. Dump reconnects every 32 bytes.

## Design (simulation, hardware path)

- `core/legic_tag.c`: pure tag-side state machine (IV -> type reply ->
  ACK -> read commands), the mirror of `core/legic_rf.c`. Tested by
  running the reader core against it directly (`tests/test_tag.c`), no
  hardware needed for the protocol logic itself.
- `core/legic_tag_hw.c` / `legic_tag_hw.h`: `legic_tag_step()` waits for
  one reader frame via a `LegicTagHw` interface and answers it 330us
  after the frame ends, same as the Proxmark sim and real cards.
- `hw/legic_st25.c` (`tag_rx`/`tag_tx`/`listen_on`/`listen_off`):
  listener transparent mode, as Momentum's own ISO15693 listener sets it
  up. Reader frames are decoded from MISO (idle high, pauses are ~12us
  low pulses; bit value from the gap between pauses). Replies are sent by
  toggling MOSI at 212 kHz for each '1' slot.
- `legic_svc.c` (`svc_simulate`): loads a saved card and runs
  `legic_tag_step` in a loop until `on_tick` returns false.
- `legic_app.c`: Simulate runs on its own `FuriThread` (not the app
  thread), so the view dispatcher stays responsive and Back can stop it
  via a flag. This was required, not optional: see the hang below.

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

## Simulation hang, fixed but unconfirmed on hardware

Running Simulate from the menu and pressing Back hung the device twice
(no USB response; needed a manual left+back reset). Two causes found by
static review after reproducing, not by a single clean test:

1. `tag_rx`'s bit-decode loop waited for the reader's next pause with no
   time limit, inside a section with interrupts masked. A reader that
   stops talking mid-frame froze the device solid. Fixed: every wait in
   that loop is now bounded by `LEGIC_TAG_END_US` (150us).
2. Simulate first ran on the app's own thread, so the view dispatcher
   could never process Back while it blocked (same root cause as "Back
   does not stop it" when reported). Moved to a dedicated `FuriThread`.
   Then it boosted that thread to `FuriThreadPriorityHigh`, which can
   starve the thread handling Back on a preemptive scheduler regardless
   of yielding (confirmed: the hang reproduced even after adding a yield).
   Fixed: the sim thread no longer raises its priority; frame timing is
   protected by masking interrupts directly, not by thread priority.

**Not yet confirmed fixed on hardware.** Before merging: start Simulate,
press Back after a few seconds, confirm the app returns to the action
menu and stays responsive (`loader info` over `ufbt cli`, or just the
screen). Repeat a few times, including right after the field was just
used for Info/Dump.

## Open

- Weak first '1' is still the main error source in reading; more margin
  may need receiver tuning (Diag sweeps filter / AM demod variants).
- Write (`legic_write`) is untested on hardware.
- Simulation: MIM22/MIM1024 not tried; no retry/robustness work yet;
  `LegicTagHw.stop` is declared but never called (the stop check lives in
  `svc_simulate`'s `on_tick` instead) -- fine functionally, worth
  reconciling later so the interface matches what is actually used.

## Run

```
make -C tests
ufbt && ufbt launch                         # close the app on the Flipper first

# Reading, against the Proxmark sim or a real card
python3 tools/pm3_sim_repeat.py left 8      # Info x8 against the sim
tools/info_n.sh 8                           # Info x8, real card on the Flipper
tools/info_n.sh 3 dump 9                    # Dump x3, real card
python3 tools/pm3_sim_repeat.py right 1 8 --trace   # Dump + sim trace

# Simulation: Proxmark reads what the Flipper simulates
tools/flipper_menu.sh 4 0.2                 # relaunch, open Saved Cards action menu
python3 tools/pm3_cmds.py "hf legic info" "hf legic dump -f /tmp/sim"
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
- A fix that "should" work is not confirmed until re-tested end to end.
  Two fixes for the same hang in a row both turned out incomplete; the
  third held up under static re-review but still needs a hardware retest.
- When a change can hang the device, say so plainly and let the user
  drive the next on-hardware test instead of running it unattended.
