# Remaining work

- Confirm the intermittent NINA centering sync warning is resolved during an
  on-sky EQ sequence. Daytime tracking, slew/sync and interrupted-movement checks
  passed with the AbortSlew correction. The historical cause remains unproven;
  correlate any recurrence with runtime tracking-transition logs.
- Support NINA Direct Guider dithering with consecutive or overlapping RA/Dec
  pulses. The field log contains a rejected second pulse at 22:15:28 because
  the current provider accepts only one pulse operation at a time.
- Reduce wide-camera startup/drain overhead (roughly seven seconds per fresh
  exposure) for practical guiding cadence.
- Improve mode-controller reporting around delayed lifecycle completion. One
  stop helper timed out before a successful shutdown ledger appeared, and a
  stock startup exceeded its readiness window before later becoming healthy.
  Preserve exclusive hardware ownership while reconciling late completion.
