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

After application exit, read-only motor queries verify idle axes and both filter
GPIO outputs must indicate idle. Stock network daemons are identified by
executable, arguments and birth time before retirement. Custom networking has its
own supervisor and does not own the independent web process. Wi-Fi/AP may restart
during handoff; USB/SSH/Telnet recovery is separate.

Startup failures attempt recovery only after the failed owner's resources have
been joined. Unknown identities or stale locks require explicit inspection.
The native runtime has no vendor WebSocket, protobuf service or media-database
dependency.
