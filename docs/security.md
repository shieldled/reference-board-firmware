# Security and production

## Security notes

- The station-mode API is **plain HTTP**. On a network you do not trust, the
  login password can be read in transit. So can a PSK set from the control
  page (`/api/psk`): anyone who captures it can control every device that
  uses it. Set a key only on a network you trust, or build with
  `CONFIG_FW_API_ALLOW_PSK_CHANGE` off and re-key through a factory reset and
  the provisioning AP.
- A login token is all most of the API asks for, and on plain HTTP anyone on
  the path can read it, as can anyone at a browser where a session is still
  open. Changing the admin password, the Wi-Fi network or the ShieldNet key,
  and a factory reset, also need the admin password in the request
  (`current`, throttled like a login), so a token alone cannot take the board
  away from its owner. The password crosses the LAN with each of these and
  with every login: only HTTPS (see the checklist) protects it. The button's
  factory reset needs no password.
- The firmware wipes the PSK, passwords and its working copies of login
  tokens from its own buffers. The token table keeps each token in RAM
  until its slot is reused, a logout or password change clears it, or the
  board restarts. Copies in esp_http_server's receive and header buffers
  (the `Authorization` header holds the token of every authenticated
  request) and lwIP's packet buffers are freed without being wiped.
- The login throttle is per client address, so one host sending wrong
  passwords cannot lock out another. Each address gets 3 wrong passwords,
  then a wait that doubles from 1 s up to 5 minutes before each further
  one: about 298 a day. Every wrong password also spends a budget shared by
  all addresses: 24, then one more every 5 minutes. While it is spent, only
  addresses that logged in since the last restart may try, so all the
  others together get about 311 a day however many they are, and each
  restart grants the 24 again. An address that has logged in is held only
  to its own wait, so each such address an attacker can use (one behind
  the admin's NAT, or one the admin's device used earlier) adds up to 298
  a day. Two or more addresses guessing together (one LAN host can use
  several) can keep the budget spent: an address that has not logged in
  since the last restart (every address, right after a restart) is then
  refused until they stop, or until someone at the board opens the login
  window (two short presses of the button). For 2 minutes it lets up to 3
  wrong passwords past the spent budget, first come, first served, except
  from addresses whose last checked password came before the presses, and
  the first right password from an address that had not logged in closes
  it. Each press gives guessers at most 3 more, but one that keeps trying
  from addresses it has not used before can spend them before the admin
  does. An attempt whose connection was reset or aborted before its
  password check is refused unchecked and not counted.
  Clients behind one NAT or proxy address share a throttle, and so does a
  host that takes over the admin's IP address.
- NVS is not encrypted by default, so anyone who can read the flash can read
  `k_dev`. For production, enable flash encryption and NVS encryption. That
  burns eFuses, which is why it is not on by default here.
- The provisioning AP password is stored for each unit so that it can be
  printed on a label. A factory reset, or the automatic erase of an NVS
  partition the firmware cannot read
  ([Flash layout](partitions.md#factory-reset)), generates a new one.
- That password is 8 digits, chosen to be easy to type. A WPA2 client's
  handshake, once captured, can be brute-forced offline in minutes, which
  exposes the PSK typed into the setup form. WPA3 clients are not exposed to
  this. Provision where nobody can listen in, or from a WPA3-capable phone.
- The HTTP server serves only requests whose `Host` header names the board
  (its IP address, `shieldled-<mac>` or `shieldled-<mac>.local`), and refuses
  a `POST`, `PUT` or `DELETE` whose `Origin` is another site. So a web page on
  another site cannot reach the API or the setup page through a visitor's
  browser by DNS rebinding, even while the setup network's DNS answers every
  name with the board's address. A router's DNS name for the board is refused
  too. A reverse proxy in front of the board must send the board's address as
  `Host` and drop `Origin`. Any host on the LAN can still read `/api/info` and
  `/api/status`.
- ICMP and IP reassembly are disabled in lwIP (transport 9.4, 5.7).

## Production checklist

This firmware is a reference design. It is built for development: the flash is
readable, the control page is plain HTTP and the logs are verbose. Work through
this list before you ship units. Items marked **(not implemented)** need code;
the others are configuration, tooling or testing.

### Security

- [ ] **Flash encryption (release mode).** Without it, anyone holding a board
  can read `k_dev`, the Wi-Fi password and the admin password hash over USB
  with esptool. Earlier Wi-Fi passwords may also remain in flash after a
  Wi-Fi change, until that page is reused. `k_dev` lets them impersonate the
  device, and the Argon2id hash can be attacked offline. Enable
  `CONFIG_SECURE_FLASH_ENC_ENABLED` in release mode. This burns eFuses and
  cannot be undone: try it on a few boards first.
- [ ] **NVS encryption.** Turn on `CONFIG_NVS_ENCRYPTION` with the HMAC-based
  scheme (`CONFIG_NVS_SEC_KEY_PROTECT_USING_HMAC`), so NVS keys are derived
  from an eFuse key rather than stored in a keys partition.
- [ ] **Secure Boot V2.** Only images signed with your key boot
  (`CONFIG_SECURE_BOOT`). Keep the signing key off the build machines, in an
  HSM or an offline machine. Release mode also disables JTAG.
- [ ] **Lock down the ROM download mode.** Choose
  `CONFIG_SECURE_ENABLE_SECURE_ROM_DL_MODE` (secure download mode: flashing
  only, no reading back) or `CONFIG_SECURE_DISABLE_ROM_DL_MODE`, so a board in
  the field cannot be read out or freely reflashed over USB.
- [ ] **HTTPS for the control page (not implemented).** Today passwords, login
  tokens and a PSK set from the control page cross the LAN in clear text. The
  intended design:
  - Generate an RSA-2048 key and an X.509 certificate for each board **at
    flashing time** on the production station, not on the board. Use the name
    `shieldled-<mac>.local`, with the MAC read through esptool.
  - Sign it with your own CA, and install the CA on the devices that open the
    control page. They then get no browser warning. Self-signed certificates
    also work, but every browser warns once.
  - Store the key and certificate in their own NVS partition (for example
    `tls`, after the app), written with `nvs_partition_gen.py` and esptool.
    Factory reset erases only `nvs`, so the certificate survives it.
  - Serve the API with `esp_https_server` on 443, with mbedTLS buffers in
    PSRAM (`CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC`). Port 80 only redirects
    (`308` keeps the method of API calls). Fall back to HTTP when no
    certificate is present.
  - Show the certificate's SHA-256 fingerprint on the OLED, on `/api/info`
    and on the setup page, so users can check it.
  - Keep the setup portal on HTTP: phones only detect captive portals over
    HTTP, and the setup network is WPA2/WPA3-protected.
  - Do not send HSTS: with private certificates on `.local` names, it can lock
    users out after a re-key.
  - Without flash encryption, the TLS key is as readable as `k_dev`.
- [ ] **PSK changes over HTTP.** Until HTTPS is in place, build with
  `CONFIG_FW_API_ALLOW_PSK_CHANGE` off, so re-keying goes through a factory
  reset and the WPA-protected setup network.
- [ ] **Setup network password.** 8 digits can be brute-forced offline from a
  captured WPA2 handshake. Use a longer random password (print it on the unit
  label or show it as a QR code on the OLED), or run the setup network
  WPA3-only (`WIFI_AUTH_WPA3_PSK`).
- [ ] **Open setup network off.** `CONFIG_FW_PROV_AP_OPEN` must be `n`.
- [ ] **Quiet the console.** The setup network password is logged at WARN on
  every unprovisioned boot (`main/app_main.c`). Remove that line, or set the
  log level to ERROR (`CONFIG_LOG_DEFAULT_LEVEL_ERROR`), if anyone can attach
  to the USB port.
- [ ] **Login lockout by several addresses.** The throttle is per client
  address, but two or more addresses guessing together (one LAN host can
  use several) can keep out every address that has not logged in since the
  last restart. Two short presses of the board button open the login
  window, which lets the admin in unless the guessers spend its 3 tries
  first. Keep the API network to hosts you trust, or accept the risk.
- [ ] **Unauthenticated endpoints.** `/api/info` and `/api/status` show the
  SSID, IP, device ID and counters to anyone on the LAN. Put them behind login
  if that matters for your installations.
- [ ] **Firmware updates (not implemented).** There is no OTA: the partition
  table has a single factory app. If units must be updated in the field, add
  `ota_0`/`ota_1` partitions, signed images (Secure Boot), and rollback
  (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`).
- [ ] **Physical factory reset.** Anyone who can hold the button for 5 s can
  wipe a unit and take it over through the setup network. Mount the board so
  the button is not reachable, if that matters. Two short presses open the
  login window, which gives guessers on the network up to 3 more wrong
  passwords per press.
- [ ] **Key management.** Generate each installation's PSK on a trusted
  machine and keep it in a password manager or vault. Re-key the installation
  if a unit is lost without flash encryption.

### Quality and reliability

- [ ] **LED signal on the real hardware.** Measure T0H, T1H and the bit
  period with a scope on all four outputs, through the level shifter, at the
  end of the longest cable. The targets are 312 ns, 625 ns and 1.25 µs. Check
  colour order and a full-length 1024 (RGB) or 768 (RGBW) strip.
- [ ] **Power.** Inject power along long strips. Confirm the supply holds at
  full white at the brightness you allow, and that the board does not brown
  out when every LED turns on at once.
- [ ] **Outputs at power-up.** Confirm OE keeps the strips dark from power-on
  until the first frame (about 1 s), with a scope on the data lines.
- [ ] **Soak test.** Stream full-size frames (4 × 1024 RGB at 30 fps) from a
  real controller for 24 h or more. Watch for crashes and resets, and check
  `refresh_errors`, `dropped` and `min_free_internal` in `/api/status`.
- [ ] **LED DMA margin.** With the flash in DIO mode, PSRAM stalls cut LED
  transfers short about once every 40 s (`gdma_link_mount_buffers ... lli
  full` in the log, a lost or torn frame). QIO mode fixed it in testing (0 in
  42 000 frames), but only by shortening the stalls. Keep the flash in QIO, and
  in the soak test confirm that `refresh_errors` stays at 0 with a controller
  streaming, the control page open and settings being saved. Any increase is
  a lost or torn frame; see
  [LED output engine](led-engine.md#psram-flash-and-the-led-dma).
- [ ] **Stack and heap margins.** The HTTP task overflowed at 8 KB (Argon2id)
  and now has 16 KB. Measure every task's high-water mark under load
  (`uxTaskGetStackHighWaterMark`) and keep at least 25 % free. Run a build with
  `CONFIG_HEAP_POISONING_COMPREHENSIVE` and
  `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` through the soak test.
- [ ] **Network faults.** Restart the access point, move it to another
  channel, give the board a new DHCP lease, and take Wi-Fi away for minutes and
  hours. The board must come back by itself, and the controller must
  reconnect.
- [ ] **Hostile input.** Fuzz the HTTP API (oversized and malformed bodies,
  slow clients), and send ShieldNet frames that are malformed, out of order or
  replayed.
- [ ] **Interoperability.** Run the libshieldnet and goshieldnet controller
  test suites against a unit.
- [ ] **Watchdogs and crash data.** Review the task watchdog timeout (30 s
  here) and keep the brownout detector on. Store core dumps in flash
  (`CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH`, encrypted under flash encryption) so
  field crashes can be analysed.
- [ ] **OLED burn-in (not implemented).** The display stays on at contrast
  `0xCF` (`main/oled.c`) and shows mostly static text, refreshed twice a second,
  for the life of the unit. OLED pixels age with use, so the label, the IP and
  the line layout will burn in within months. Before shipping units with a
  display:
  - blank the display (SSD1306 `0xAE`) after a few minutes without a change of
    state, and wake it on a button press or an event (setup mode, a controller
    connecting, an error);
  - lower the contrast (`0x81`) for normal operation, keeping full contrast
    only while someone is likely to be looking, such as in setup mode;
  - shift the text by a pixel or two now and then, so the same pixels are not
    lit all the time;
  - or leave the display off by default and turn it on from the button or the
    API.
- [ ] **Wi-Fi country.** The firmware does not set a regulatory domain. Set it
  for your markets with `esp_wifi_set_country_code`.
- [ ] **Releases.** Build from a git tag, so the version reads `v1.2.0`
  rather than a `-dirty` hash. Pin the build image by digest
  (`espressif/idf@sha256:…`), and keep `dependencies.lock` and the
  libshieldnet submodule pinned. Archive the ELF of every release to decode
  field backtraces.
- [ ] **Production flashing.** Script the station: flash the bootloader,
  partition table and app (and the TLS partition once HTTPS exists). Read the
  MAC, record it with the unit's serial number, then boot once and record the
  setup network password for the label.
- [ ] **SD card.** FAT can be corrupted by a power cut during a write. If the
  card holds anything important, write files only when needed and test pulling
  the power mid-upload. Recording writes the card every second for as long as it
  runs: test pulling the power while recording too, and keep a backup of what
  matters on the card.
