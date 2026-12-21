# Changelog

How to make a release: [docs/release.md](docs/release.md).

## Unreleased

## 1.1.0 - 2026-12-21

### Changed

- `PUT /api/wifi`, `PUT /api/psk` and `POST /api/factory-reset` need the
  admin password again in `"current"`; `POST /api/factory-reset` now takes a
  JSON body. The control page asks for it.
- A Wi-Fi change is stored as given, with no trial and no fallback to the
  previous network; a factory reset (hold the button 5 s) restores setup.
- The HTTP server refuses a request whose `Host` or `Origin` is not the
  board's own address or name (DNS rebinding).
- A short press of the button toggles the demo once 400 ms pass with no
  second press.

### Added

- Recording of controller frames to the SD card and playback of recordings
  (`.slr` files): `/api/record`, `/api/playback`, autoplay, and a 1-5 s button
  hold to start or stop playback.
- Two short presses of the button open a 2-minute login window: up to 3
  password tries get past a spent login throttle.
- `GET /api/status` reports the ShieldNet mDNS record.
- An SD upload that replaces a file survives a power cut.

### Fixed

- The login throttle is kept per client address with a shared budget, so one
  client guessing cannot lock the admin out.
- The board stays up, with ShieldNet and the button working, when Wi-Fi or
  the HTTP API cannot start.
- A factory reset is never cut short by a restart.
- The SD card is never unmounted during an HTTP transfer or the button's file scan.
- LEDs past a shorter frame, with output off or at a restart are blanked.
- Setup stores the admin password last and clears one left by an unfinished
  factory reset first.
- The captive DNS answers only class IN and ANY, and answers a query with
  more than one question with FORMERR.
- Password fields on the control and setup pages are cleared after every
  request.
- ShieldNet reads the LED layout as one snapshot and undoes a failed start.

## 1.0.1 - 2026-12-16

- 256 LEDs per output on first boot.
- Control page: four status columns only from about 750 px, so the IP address
  is never cut off.
