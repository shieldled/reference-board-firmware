# ShieldNet

- **Socket:** UDP on the station address, port `CONFIG_FW_SN_PORT` (default 7700).
- **mDNS service:** `_sled_s3._udp`, published once the UDP socket is bound,
  so never for a port nothing listens on; `GET /api/status` reports it as
  `shieldnet.mdns`, which stays `false` until a restart if mDNS refuses it.
  The TXT record has `type=LedMatrix`, `label` and `caps`. The HTTP API is
  advertised as `_http._tcp` from boot.
  - The instance name is a UUID whose last 12 hex digits are the MAC, for
    example `3f9a1c2e-7b40-8d15-a6e2-24ec4a1b2c3d`. A controller takes the
    `device_id` from it, `MAC || 00 00`, as application 8 specifies. The other
    digits are a hash of the MAC, so the name is stable across restarts.
  - The host name is `shieldled-<mac>`.
- **Geometry:** 4 strips × the configured LEDs per output, with `bpp` 3 (RGB)
  or 4 (RGBW).
- **Buffers:**
  - The envelope is 16448 bytes. A full frame, 4 × 1024 pixels × 4 bytes plus
    the 28-byte header and the 16-byte tag (16428 bytes), fits in one message.
  - The agent's receive buffers (`raw`, `dec`, `decomp`) are that size each and
    live in PSRAM.
  - A full frame is 13 KCP segments. The device advertises `rcv_wnd` 64, about
    four frames in flight, with a 10 ms KCP interval and a 5 ms tick. KCP
    segments are allocated in PSRAM.
  - `SN_SEND_QUEUE_MAX` is 6144, the value transport 11 gives for a constrained
    board: the device only sends small responses.
- **UDP and Wi-Fi buffers:** lwIP's UDP mailbox holds 64 datagrams, matching
  `rcv_wnd`. Wi-Fi has 16 static and 64 dynamic RX buffers and a block-ack
  window of 16. Wi-Fi and lwIP buffers are allocated in PSRAM, and there are
  16 lwIP sockets. Datagrams are at most `SN_WIRE_MTU` (1400), so they never
  fragment.
- **Pixel frames:** shown on arrival (no `pts`). A short frame keeps the pixels
  after it. STATUS `frames` counts output refreshes, whatever drove them. `SET_BRIGHTNESS` scales the output live and is not saved.
  `SET_OUTPUT` (output enabled) sends black, then releases the OE line.
- **Tasks:** one receives datagrams (admission and envelopes), one runs the agent
  (commands and frames), and libshieldnet's tick task drives the timers.
- **Start-up:** the device starts once the station has an address, with fresh
  `cookie_secret` and `admission_epoch` from the hardware RNG. If it cannot
  start (no memory for its buffers or tasks, no usable `k_dev`), it releases
  what it had set up, is not retried until a restart, and `GET /api/status`
  reports `shieldnet.failed`. If the UDP port cannot be bound (another socket
  holds it), it retries every second and `shieldnet.bind_errno` holds the
  error (112 is "address in use"); it is `0` once the port is bound.
- **Socket and addresses:** one UDP socket stays open for the device's lifetime
  (in station mode the STA interface is the only one), and the prefix table
  follows the station address. A new address ends the session.

Demo mode and playback of an SD card recording are switched by the button, the
HTTP API or the start-up recording; each turns the other off. While either is
on, the output is not the controller's: its PIXEL_FRAMEs are dropped and
counted in STATUS `dropped`.
