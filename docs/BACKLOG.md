# Remaining work

- Complete fast-slew hardware validation: yaw in both directions, pitch in the
  positive direction and short GoTo moves passed. Negative pitch stopped short
  with uncertain position feedback. Check physical clearance/end-stop state,
  inspect MCU fault diagnostics and repeat before deploying the faster build.
- Verify EQ tracking, target pointing and a complete NINA sequence on the sky.
  Indoor relative-motion and camera-download tests do not validate sky pointing.
