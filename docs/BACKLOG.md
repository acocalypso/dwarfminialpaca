# Remaining work

- Confirm the intermittent NINA centering sync warning is resolved during an
  on-sky EQ sequence. Daytime tracking, slew/sync and interrupted-movement checks
  passed with the AbortSlew correction. The historical cause remains unproven;
  correlate any recurrence with runtime tracking-transition logs.
- Reduce wide-camera startup/drain overhead (roughly seven seconds per fresh
  exposure) for practical guiding cadence.
