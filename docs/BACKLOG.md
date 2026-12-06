# Remaining work

- On 1.1.5.19 hardware: test the removal package, and an official firmware
  update over an installed add-on (page must stay up and report `reinstall` or
  `await_release`). Both are covered only by the sandbox tests so far.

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
