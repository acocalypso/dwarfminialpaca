# Architecture

The runtime owns one controller with independent camera, mount, filter and focus
state. `alpaca_http.c` provides HTTP/UDP transport; `alpaca.c` and
`alpaca_contract.c` implement operations and capability/error handling.
`controller.c` serializes provider lifetimes, configuration and image ownership.

## Providers

- `mini_camera.c` binds tele RAW capture through the existing Linux interfaces.
  Camera binding/job/raw/pipeline/prepare modules manage controls, streaming,
  frame ownership and cleanup. Four startup frames are drained before delivery.
- `mini_motor.c`, `mount_model.c` and motor protocol/transport/session modules
  serialize the UART and handle movement, tracking, guiding and completion.
  Read-only focus shares that transport.
- `mini_filter.c` and filter binding/control/Linux modules manage GPIO selection
  and asynchronous completion.
- `temperature.c` reads CPU temperature. `site_store.c` persists location;
  network/time-sync modules maintain application UTC without setting the OS clock.

For physical providers, shutdown signals are blocked before worker creation. A dedicated signal thread
joins providers and retries retained cleanup before exiting. Stock must not start
while the runtime retains hardware ownership.

## Management

The mode controller checks PID, birth time, executable path and pinned application
bytes. The web service queues fixed mode enums through private files, with random
form tokens and origin checks. Browser values never become shell commands.

Three processes have separate jobs, and only one of them may own hardware:

| Process | Started by | Owns |
|---|---|---|
| Management service `manager.sh` | `/etc/init.d/S20openmini-manager` at every boot | the web process on 11112 and read-only diagnostics |
| Mode controller `mode-control.sh` | `/userdata/run.sh` (add-on launcher) | the application (stock Bilbo or Alpaca) and the network handoff |
| Official startup | `/userdata/run.sh` (vendor) when the launcher is gone | stock Bilbo only |

The management hook is independent of `run.sh`, so an official update that
rewrites the startup removes the controller but not the browser page. The
manager never starts, stops or replaces an application. Every five seconds it
publishes `/tmp/openmini-control/diagnostics` (fixed keys and characters):
detected firmware (Bilbo MD5 against the baseline table generated from
`tools/firmware_baselines.py`), compatibility, startup hook, controller,
hardware owner by `/proc/*/exe`, integrity of the pinned files (every five
minutes) and a recommended action. The web process serves it as
`GET /diagnostics`, and in managed mode permits Alpaca only when the manager
reports `alpaca_allowed=yes` and the controller publishes `alpaca.enabled=true`.
Wi-Fi changes require a running controller.

Kits for firmware that is registered but not hardware-verified are built with
Alpaca disabled in the controller (`@ALPACA_ENABLED@`); the validation kit
(`--allow-unverified-firmware`) enables it.

After application exit, read-only motor queries verify idle axes and both filter
GPIO outputs must indicate idle. Stock network daemons are identified by
executable, arguments and birth time before retirement. Custom networking has its
own supervisor and does not own the independent web process. Wi-Fi/AP may restart
during handoff; USB/SSH/Telnet recovery is separate.

Startup failures attempt recovery only after the failed owner's resources have
been joined. Unknown identities or stale locks require explicit inspection.
The native runtime has no vendor WebSocket, protobuf service or media-database
dependency.
