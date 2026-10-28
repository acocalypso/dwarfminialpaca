# Remaining work

- Recheck the field client's "mount not connected" direction-pad message after
  installing the tracking-offset getter fix. The supplied log contains unsupported
  rate reads but no failed MoveAxis request, so the disconnect cause is unproven.
  Correlate any recurrence with the client's full log and Mini manual-request log.

- Confirm the intermittent NINA centering sync warning is resolved during an
  on-sky EQ sequence. Daytime tracking, slew/sync and interrupted-movement checks
  passed with the AbortSlew correction. The historical cause remains unproven;
  correlate any recurrence with runtime tracking-transition logs.
