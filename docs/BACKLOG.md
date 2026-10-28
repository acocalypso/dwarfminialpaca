# Remaining work

- Confirm the intermittent NINA centering sync warning is resolved during an
  on-sky EQ sequence. Daytime tracking, slew/sync and interrupted-movement checks
  passed with the AbortSlew correction. The historical cause remains unproven;
  correlate any recurrence with runtime tracking-transition logs.
- Support NINA Direct Guider dithering with consecutive or overlapping RA/Dec
  pulses. The field log contains a rejected second pulse at 22:15:28 because
  the current provider accepts only one pulse operation at a time.
