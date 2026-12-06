# Remaining work

- Hardware validation of official firmware 1.1.5.19 on a Mini (list in
  [FIRMWARE-1.1.5.19.md](FIRMWARE-1.1.5.19.md#hardware-validation-still-needed-on-11519)):
  vendor acceptance of the 1.1.5.19 -> 1.1.5.20 upload, first-boot ledger and
  cache restoration, management page and diagnostics, stock under the
  controller (app connection, cloud features), stock/Alpaca handoff with the
  validation kit, camera, mount, filters, focuser position and removal. After it
  passes, change the 1.1.5.19 registry level to `verified`.
- Confirm on hardware that `S20openmini-manager` starts the page at boot after
  `S20linkmount`, and keeps it after an official update rewrites `run.sh`.

- Recheck the field client's "mount not connected" direction-pad message after
  installing the tracking-offset getter fix. Live Mini checks passed both rate
  reads and short positive/negative MoveAxis runs on both axes, including stop
  feedback and a retained connection. The full PINS/Touch-N-Stars log contains
  unsupported rate reads but no failed MoveAxis request or intervening mount
  disconnect, so the UI message's cause remains unproven. Correlate any recurrence
  with the client's full log and Mini manual-request log.

- Confirm the intermittent NINA centering sync warning is resolved during an
  on-sky EQ sequence. Daytime tracking, slew/sync and interrupted-movement checks
  passed with the AbortSlew correction. The historical cause remains unproven;
  correlate any recurrence with runtime tracking-transition logs.
