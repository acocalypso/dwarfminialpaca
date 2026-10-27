# Alpaca devices

HTTP defaults to 11111 and discovery to UDP 32227. Device number is 0 for Camera,
Telescope, FilterWheel and Focuser. Names use `Dwarf_Mini_<identifier>`, derived
from the device serial or supplied through `--device-id`.

Physical providers are opt-in: `--mini-camera`, `--mini-mount`, `--mini-filter`
and `--mini-focuser-readonly`. Simulation cannot be mixed with physical providers.

## Camera

The IMX662 tele camera has a 1920×1080 color sensor with 2.9 µm pixels. Its RAW
profile delivers undebayered 12-bit RGGB Bayer samples in 16-bit containers;
clients debayer these samples to produce a color image. Alpaca reports
SensorType=RGGB and BayerOffsetX=BayerOffsetY=0. Gain ranges from 0–240,
with approximately 27 µs to 190 seconds integration. Exposure-latch timing and
optical calibration remain hardware-dependent. ImageBytes and JSON share a
retained frame snapshot. CCDTemperature reports CPU temperature; no cooling
control is advertised.

## Mount and time

Manual control requires validated yaw/pitch bits in `--mini-mount-directions`.
Coordinate operations require a known pointing sync, site and UTC. No pointing
reference is invented on connect; disconnect, restart or uncertain feedback
invalidates it. Equatorial slews require tracking enabled. Unsupported home/park
operations return an explicit error.

`--mini-mount-travel yaw,pitch` sets a session envelope.
`--mini-mount-unrestricted` explicitly omits that envelope and requires validated
directions. Neither option supplies absolute encoder calibration.

Clients can set UTCDate, SiteLatitude, SiteLongitude and SiteElevation. UTC is an
ISO8601 timestamp ending in Z. `--site-settings /absolute/path` enables persistent
site settings. Optional `--time-server NUMERIC_IP` updates application UTC without
changing the Linux clock.

## Filters and focus

Filter positions represent command history, not independent optical feedback.
Initial position can be unknown; moves complete asynchronously.

Focus remains read-only for the mechanically damaged device. Connection and
telemetry perform no movement, homing or autofocus.

## Clients

Select these devices in NINA's Alpaca chooser or configure the Mini's address and
port 11111. Finish operations and disconnect before changing modes. Reconnect
after mode/network changes; a fresh mount connection needs a new pointing sync.
