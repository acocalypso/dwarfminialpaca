# Remaining work

- Diagnose intermittent Tracking=false during NINA centering in EQ mode.
  The 27 October field sequence completed, but NINA refused seven syncs.
  Verify the AbortSlew tracking correction on the Mini and correlate any
  remaining failures with runtime tracking-transition logs.
- Support NINA Direct Guider dithering with consecutive or overlapping RA/Dec
  pulses. The field log contains a rejected second pulse at 22:15:28 because
  the current provider accepts only one pulse operation at a time.
