# Alpaca devices

HTTP defaults to 11111 and discovery to UDP 32227. The tele camera, Telescope,
FilterWheel and Focuser use device number 0; the wide camera uses camera number
1. Names use `Dwarf_mini_<device>_<last-five-ID-characters>`, derived from the
device serial or supplied through `--device-id`. Shorter identifiers are kept
in full. Device labels are `camera`, `wide_camera`, `mount`, `focuser` and
`filterwheel`. The stable UniqueIDs retain the full identifier, preserving saved
connections. DriverInfo credits **Author: Christian Wöhrle**, visible in NINA's
equipment Driver info after connection.

Physical providers are opt-in: `--mini-camera`, `--mini-wide-camera`, `--mini-mount`, `--mini-filter`
and `--mini-focuser` (healthy unit) or `--mini-focuser-readonly` (damaged unit).
Simulation cannot be mixed with physical providers.

## Camera

The IMX662 tele camera has a 1920×1080 color sensor with 2.9 µm pixels. Its RAW
profile delivers undebayered 12-bit RGGB Bayer samples in 16-bit containers;
clients debayer these samples to produce a color image. Alpaca reports
SensorType=RGGB and BayerOffsetX=BayerOffsetY=0. Gain ranges from 0–240,
with approximately 27 µs to 190 seconds integration. Exposure-latch timing and
optical calibration remain hardware-dependent. ImageBytes and JSON share a
retained frame snapshot. CCDTemperature reports CPU temperature; no cooling
control is advertised.

The OS02K10 wide camera is a separate device named
`Dwarf_mini_wide_camera_<last-five-ID-characters>`, at `/api/v1/camera/1/`. Its profile is
1920x1080 color, 2.9 micrometre pixels, undebayered 12-bit BGGR in 16-bit
containers. It reports SensorType=RGGB with BayerOffsetX=BayerOffsetY=1 so
clients reconstruct the BGGR layout. Gain is exposed in sensor register units
from 0 to 2500; exposure requests range from 14 microseconds to 30 seconds.
Low gains follow the shipped driver's minimum digital-gain floor.
Reported duration follows register quantization, rather than a calibrated
measurement of optical integration.

LastExposureStartTime uses the retained frame's monotonic timestamp and the UTC
mapping from the request, with millisecond precision. For a start-of-exposure
timestamp the driver reports that instant directly. For an end-of-frame
timestamp it subtracts the register-derived integration duration. This estimate
includes any uncalibrated sensor readout delay. If the timestamp is unavailable
or implies a start before the request, the driver reports ValueNotSet.

Both cameras have independent connection, exposure, gain, ROI and retained-image
state. ImageBytes and JSON are available for each. Disconnecting or aborting one
camera does not clear the other's image. Both report CPU temperature. The add-on
bundle enables both cameras; rediscover Alpaca devices in NINA to select camera
number 1. The tele camera's device number and UniqueID stay the same, so saved
imaging profiles continue to identify it after the display-name change.

The wide camera retains an idle video handle while connected, avoiding repeated
pipeline power-up during format checks and between exposures. Every exposure
still starts a fresh RAW stream, drains startup frames and checks the timestamp
against the requested integration interval. Wide EOF frames must also clear a
100 ms guard after control readback, excluding startup images captured during
programming or sensor latch delay without draining full long exposures.
Abort, disconnect and mode shutdown
join the worker, restore owned settings and release the connection handle. An
exposure after abort can reopen it without reconnecting the Alpaca device.

On the tested Mini, connected wide exposures of 1-100 ms became ready in about
1.0-1.2 seconds, a 1-second exposure in about 2.5 seconds and a 30-second exposure
in about 32 seconds. Connection/reopen adds pipeline startup time; image download
and client processing add their own latency. These are measured capture timings,
not a guarantee of continuous guide-stream frame rate or on-sky guiding quality.

## Mount and time

Manual control requires validated yaw/pitch bits in `--mini-mount-directions`.
`RightAscensionRate` and `DeclinationRate` reads return zero: custom tracking
offsets are not supported, so both corresponding `CanSet` properties remain
false and writes return NotImplemented. Manual direction controls use `MoveAxis`
and `AxisRates`, independently of these tracking offsets. Manual start/stop
requests log their axis, rate, client and result for troubleshooting.
During a GoTo, MoveAxis with rate zero cancels the coordinated move on both
axes. Manual motion times out after three seconds without contact from the
controlling client. On timeout tracking is disabled to prevent a return to the
previous target. Polling Slewing from that client counts as contact. Always
send a zero rate to end manual movement normally.

Alt/Az tracking stops and clears the pointing reference if either axis needs
more than 0.2 degrees of correction in one step, for example after a clock or
site change or near the zenith. EQ tracking uses the same correction limit
and also stops after a gap of three seconds or more between tracking checks.
A failed mount stop disables tracking and invalidates the reference. Verify
the halt with `AbortSlew`. Check the time and site, then sync again.

Manual AxisRates exposes 0.000140625?18 degrees/second. Larger coordinate
slews request 18 degrees/second, using coarser microsteps to stay within the MCU
pulse-frequency range; a final fine-step correction preserves pointing
resolution. Small GoTo corrections use fine steps at up to 2 degrees/second.
Tracking and guiding retain their fine-step policy. Reconnect the mount after
updating so clients refresh AxisRates, then select the desired manual rate.
Coordinate operations require a known pointing sync, site and UTC. No pointing
reference is invented on connect; disconnect, restart or uncertain feedback
invalidates it. Equatorial slews require tracking enabled. Unsupported home/park
operations return an explicit error.

`AbortSlew` leaves idle tracking unchanged. Cancelling an active slew restores
tracking at the stopped position when MCU completion feedback remains valid.
An interrupted synchronous slew reports InvalidOperation (0x40B) after a
verified abort, even if a new slew starts immediately. A disconnect reports
NotConnected. A failed halt or uncertain position disables tracking and requires recovery;
use `Tracking=false` when you intend to stop sidereal tracking. Runtime logs
record tracking changes and tracking/abort requests for troubleshooting.

PulseGuide accepts overlapping RA and Dec pulses, including NINA Direct Guider
dithers. Each sky axis keeps its own duration and guide rate; finishing the
shorter pulse does not stop or restart the longer one. The combined sky motion
and sidereal tracking are projected onto the physical axes in both EQ and
Alt/Az modes. IsPulseGuiding stays true until every active pulse has expired
and its finite motor stages have completed with verified feedback.

One pulse per sky axis can be active at a time. A new pulse on that same axis
returns an explicit busy error; a zero-duration pulse does nothing. AbortSlew,
Tracking=false and disconnect cancel both pulses. AbortSlew preserves tracking
when the stopped position remains valid. Guiding requires a pointing reference
and site/UTC, even when EQ mechanical tracking started without a reference.
See the [ASCOM pulse-guide contract](https://ascom-standards.org/newdocs/pulseguide-faq.html).

In NINA, connect the Mini mount and camera, then select **Mount Dither** under
Equipment > Guider and connect it. Set the telescope focal length to 150 mm
for the telephoto camera (6.7 mm for the wide camera); an unset focal length
leaves the dither pixel scale undefined. After setting site/UTC and syncing a
solved pointing position, enable tracking. Leave **Dither in RA only** off for
two-axis dithering and enable Dither on the sequence exposure row or add a
Dither instruction in the advanced sequencer. The minimum settle time is a
fixed wait; Direct Guider does not measure guide-star settling or provide
closed-loop guiding.

`--mini-mount-travel yaw,pitch` sets a session envelope.
`--mini-mount-unrestricted` explicitly omits that envelope and requires validated
directions. Neither option supplies absolute encoder calibration.

Clients can set UTCDate, SiteLatitude, SiteLongitude and SiteElevation.
On the Mini each unset site property returns InvalidOperation (0x40B).
Explicit zero values are valid. SiderealTime requires both UTC and longitude
and returns ValueNotSet (0x402) if either is missing. The simulator retains
its default zero site coordinates. UTC is an
ISO8601 timestamp ending in Z. `--site-settings /absolute/path` enables persistent
site settings. Optional `--time-server NUMERIC_IP` updates application UTC without
changing the Linux clock. Until a client sets UTCDate or a time server supplies
UTC, reading [UTCDate](https://ascom-standards.org/newdocs/telescope.html#Telescope.UTCDate)
on a connected hardware mount returns InvalidOperation (1035, 0x40B). This
allows NINA to initialize the clock on connection. SiderealTime returns
ValueNotSet (1026, 0x402) until UTC is available. Horizontal coordinates also require site and pointing information.
Both cameras can expose without UTC. LastExposureStartTime then returns
ValueNotSet for that image, even if UTC is supplied later. LastExposureDuration
and image download remain available. A new exposure uses the shared mount clock.
Simulation uses the host clock until UTC is supplied explicitly.

### First pointing reference in NINA

After entering Alpaca mode or reconnecting after the reference was lost:

1. Connect the camera and mount. Send the observing site's latitude, longitude
   and current UTC from the client to the mount.
2. Point at a star field using manual axis control. In physically polar-aligned
   EQ mode, stop manual movement and enable tracking before solving. EQ tracking
   can start without a pointing reference.
3. In NINA's Plate Solving panel, solve the current field with **Sync** enabled
   and **Reslew to Target** disabled. Use a blind solve if the initial pointing
   is unknown. Ensure mount-coordinate syncing is enabled in NINA.
4. Once the sync succeeds, keep tracking enabled. Equatorial target slews can
   now run.

The first SyncToCoordinates establishes the reference; it does not move the
mount. NINA requires Tracking=true before it will send this command. In Alt/Az
mode, use a client that can sync a plate-solved reference with tracking off,
then enable tracking before returning to NINA. An unsolved target coordinate
is not a valid initial reference. Site/time alone cannot establish where the
camera is pointing.
If NINA cannot start its solve while mount coordinates are unset, solve a current
camera image independently and send its solved RA/Dec with SyncToCoordinates,
then enable tracking. Do not use a slew command to establish the reference.

See [NINA's plate-solving documentation](https://nighttime-imaging.eu/docs/master/site/pdf/Manual.pdf)
for the Sync and Reslew options.

### EQ mode and TPPA

Select the physical setup before enabling Alpaca in the browser: **Alt/Az**,
**EQ northern celestial pole**, or **EQ southern celestial pole**. Return to
DWARFLAB mode before changing geometry, then reconnect the Alpaca mount in NINA
so it reads the new alignment type. This choice changes the native coordinate
model; it does not tilt or polar-align the hardware. The boot default remains
stock. The browser selection lasts for this controller session; a controller
restart restores the bundle's configured default geometry.

For command-line operation use `--mini-mount-mode altaz|eq-north|eq-south` with
validated directions and an explicit travel configuration. Deployment bundles
accept the corresponding `--mount-mode` option. The default is `altaz`.

In EQ mode the primary axis follows hour angle and the secondary follows
declination. AlignmentMode reports Polar (1), not GermanPolar; no meridian flip
is modeled. SideOfPier and DestinationSideOfPier are not implemented because
the Mini has no German-equatorial pier-side model; clients may display
**Unknown**. This does not indicate failed tracking. In NINA, open **Options ?
Imaging ? Auto Meridian Flip** and turn **Use Telescope Side of Pier** off.
Disable automatic meridian flips in your sequence (including the Meridian Flip
trigger in Advanced Sequencer). Do not configure the Mini as German equatorial
or rely on a meridian flip for cable clearance.

The selected hemisphere reverses the sky-to-axis mapping. Wiring
bits remain the separately validated physical directions. EQ assumes the base's
primary axis has been physically aimed at the selected celestial pole, as in
[DWARFLAB's EQ setup guide](https://help.dwarflab.com/en/docs/dwarf-mini-equatorial-setup-guide).

EQ sidereal tracking can start before a pointing sync, site or UTC is set,
because it is rotation about the polar axis at the sidereal rate. It moves only
the primary axis. Manual primary-axis motion suspends that tracking, and a zero
rate resumes it from the new position. Site/UTC and a solved pointing sync remain
required for coordinate readout, target slews and guiding. The Alt/Az model
continues to require a reference before tracking.

For NINA TPPA, select EQ with the correct physical setup, connect, send site/UTC,
and use **Start from current position**. Enable tracking, solve and sync the
current star field before starting if NINA needs initial mount coordinates.
Automatic sweeps use primary-axis MoveAxis; its sign is physical and TPPA's
East Direction setting must match the actual direction. A successful daytime
motor test does not establish polar alignment or sky pointing accuracy.
See the [TPPA requirements](https://github.com/isbeorn/nina.plugin.polaralignment/blob/master/PolarAlignment/FAQ.md).

## Filters and focus

Filter positions represent command history, not independent optical feedback.
The first connection in Alpaca mode selects Astro if no successful filter
command is known. Reconnecting within the same runtime sends the last
successfully commanded slot to hardware again before reporting it. The Mini
has no independent filter position feedback to detect a silent reset while
connected. Filter moves requested by a client complete asynchronously.

Healthy units can enable `--mini-focuser`. Position is the MCU's absolute pulse
count, read with selector 8. The permitted command domain is 0–702 counts,
matching the stock application's focus domain; it is not an independent
measurement of mechanical travel. Move uses finite commands and completes only
after idle feedback at the requested position. Halt and disconnect stop owned
movement; a failed halt retains ownership for cleanup. New targets are rejected
while a move is in progress. Connection never homes or moves the focuser.

The 1.1.4.19 stock trace established selector 8, speed word 305, zero second word
and finite pulse counts. A one-count command changed measured position by one.
Position feedback supplies the direction calibration; reset-required or invalid
position replies prevent movement. Return to stock for its initialization when
a reference is missing. Temperature compensation and a microns-per-step value
are not advertised. NINA may perform its own image-based autofocus using Move.
These asynchronous operations follow the [ASCOM focuser interface](https://www.ascom-standards.org/newdocs/focuser.html).

On a healthy Mini running 1.1.4.19, short moves in both directions, an interrupted
move using Halt, invalid-target rejection and reconnect passed with real MCU
position feedback. NINA 3.2 connected and moved from position 33 to 35 and back
to 33. Full-range travel and an image-based autofocus curve remain unverified.

`--mini-focuser-readonly` preserves the mechanically damaged unit's telemetry
without motion, homing or autofocus. The deployment modes are mutually exclusive.

## Clients

Select these devices in NINA's Alpaca chooser or configure the Mini's address and
port 11111. Finish operations and disconnect before changing modes. Reconnect
after mode/network changes; a fresh mount connection needs a new pointing sync.

On Windows PCs with VPN or virtual network adapters, a client can broadcast
discovery through an interface that cannot reach the Mini. Direct discovery on
the LAN and USB interfaces was verified; the NINA check on such a PC required a
temporary discovery response from the Mini to the client's listening socket.
That diagnostic helper is not installed as a service or included in the runtime.
If discovery misses the Mini, use a client supporting an explicit address, or
check which interface carries its discovery broadcast. Saved device entries can
connect directly once the Mini has been discovered.
