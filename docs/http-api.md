# HTTP API

The API is JSON on port 80, and request bodies must be `application/json`.

Every request must name the board in its `Host` header: its IP address,
`shieldled-<mac>` or `shieldled-<mac>.local` (a final `.` is allowed), with or
without `:80`, letters in any case. Any other host (another name for the same
address, such as a router's DNS name or a proxy's, or an IPv6 address) gets
`403` `host not allowed`. A `POST`, `PUT` or `DELETE` with an `Origin` header
must come from `http://` and one of those hosts, or it gets `403`
`origin not allowed`; so does `Origin: null`. A request without `Host`
(HTTP/1.0) is served. This stops DNS rebinding: a web page on another site
reaching the board through a visitor's browser. In setup mode the only host is
`192.168.4.1`, and a request for any other host is redirected (`302`) to
`http://192.168.4.1/`.

If another device on the network also answers to `shieldled-<mac>.local`,
mDNS can rename the board, normally to `shieldled-<mac>-2.local`, and that
name gets `403` `host not allowed`. Use the IP address instead (the OLED
shows it before the ShieldNet port, and the serial console logs it), or
restart the board once the other device has gone.

Request bodies are limited by `Content-Length`, checked before any of the body
is read:

| Route | Body limit |
|---|---|
| JSON endpoints | 2 KiB (most handlers accept 512 bytes) |
| SD uploads | `CONFIG_FW_SD_MAX_UPLOAD_KB` |
| Every other route | none allowed |

An oversized body gets `413`. Any request with a body that is refused (`401`,
`413`, `415`, …) gets `Connection: close`, and the device closes the connection
instead of reading the rest. A body must arrive within 10 s plus 1 s per 8 KiB,
and the server waits at most 1 s for each receive or send on a connection.
Authenticated calls send
`Authorization: Bearer <token>`, using the token from `/api/login`. Tokens are
kept in RAM: there are 4 slots, each valid for 12 h, and a restart logs everyone
out. Wrong passwords are throttled per client address: after 3 from one
address, the wait before each further attempt from it doubles, up to 5
minutes, and other addresses are not slowed. All addresses together get 24
wrong passwords, then one more every 5 minutes; while that budget is spent,
only addresses that logged in since the last restart may try, and those the
login window lets in: two short presses of the board button open it for 2
minutes, for up to 3 wrong passwords, first come, first served, except from
addresses whose last checked password came before the presses; the first
right password from an address that had not logged in closes it. A throttled
attempt is refused before the password is checked, even the right one. The
same throttle applies to the admin password that `PUT /api/password`,
`PUT /api/wifi`, `PUT /api/psk` and `POST /api/factory-reset` take again as
`current`, so a token alone (on plain HTTP, anyone on the path can read one)
cannot change the password, move the board to another network, re-key it or
wipe it. A wrong or missing `current` gets `403` `current password is wrong`
and counts as a wrong password; a throttled one gets `429`
`too many attempts, try later` (without `Retry-After`).

| Method and path | Auth | Body → response |
|---|---|---|
| `GET /` | – | Control page |
| `GET /api/info` | – | firmware, device_id, hostname, label, mDNS service and instance, port, caps, envelope, `max_leds` per type |
| `GET /api/status` | – | Wi-Fi, IP, RSSI, uptime, free internal RAM and PSRAM, ShieldNet (`running`, `listening`, `failed`: the device could not start and is not retried until a restart, `bind_errno`: the error of the last failed attempt to open the UDP socket or bind its port, `0` once bound, `mdns`: the `_sled_s3._udp` record is published (`false` before the bind, after a failed start, if mDNS did not start, and until a restart if mDNS refused the record), and the counters), LEDs (type, count, refreshes), demo, SD, `record` (the counters of `GET /api/record`, without the file name), `playback` (`on`, `frames`, `loops`, `reason`, without the file name) |
| `GET /api/effects` | – | `{"effects":[{"id","name"}],"speed_min","speed_max"}` |
| `POST /api/login` | – | `{"password"}` → `{"token","expires_in"}` (429 + `Retry-After` when throttled) |
| `POST /api/logout` | ✓ | Ends this token |
| `GET /api/config` | ✓ | `{"label","led_type","leds","max_leds","brightness","port","psk_change"}` |
| `PUT /api/config` | ✓ | Any subset of `label`, `led_type` (`"rgb"` or `"rgbw"`), `leds`, `brightness`, `port` → the new config and `restart_required`: true while the saved `port` differs from the port ShieldNet was started with (a new port takes effect after a restart). The output brightness changes only when `brightness` is sent. A new `led_type` without `leds` clamps the count to that type's maximum |
| `GET /api/demo` | ✓ | `{"on","effect","name","speed"}` |
| `PUT /api/demo` | ✓ | Any subset of `{"on","effect","speed"}`; `on: true` stops playback |
| `PUT /api/wifi` | ✓ | `{"ssid","password","current"}` (`password` omitted: open network; `current`: the admin password), then restart. The network is not tested: the board keeps trying it until it gets an address, so a network that is not in range yet can be stored in advance. With a wrong SSID or password the board cannot be reached until a factory reset (hold the button 5 s or more, then release). Errors: 400 (`ssid: 1-32 characters, password: empty, 8-63 characters or 64 hex digits`, also when `ssid` or `password` is not a string), 403 (`current password is wrong`), 429 (`too many attempts, try later`), 500 (`saving failed`) |
| `PUT /api/psk` | ✓ | `{"psk":"<64 hex>","current"}` (`current`: the admin password): new `k_dev`, then restart. The control page's ShieldNet key card uses it. `CONFIG_FW_API_ALLOW_PSK_CHANGE` turns it off (`GET /api/config` reports `psk_change`). Errors: 400 (`psk: 64 hexadecimal digits`), 403 (`current password is wrong`), 429 (`too many attempts, try later`), 500 (`saving failed`) |
| `PUT /api/password` | ✓ | `{"current","new"}`, then every session is logged out |
| `POST /api/reboot` | ✓ | Restart |
| `POST /api/factory-reset` | ✓ | `{"current"}` (the admin password; 403 `current password is wrong`, 429 `too many attempts, try later`; without a JSON body, 415 or 400; 503 `restarting` while a restart is already pending). Answers, then unmounts the SD card, erases NVS and restarts in setup mode. The answer goes out before the erase, so a failed erase cannot be reported here: the board logs `factory reset: erasing NVS failed: <error>` on the serial console and restarts with its old settings, or part of them (see [partitions.md](partitions.md#factory-reset)) |
| `GET /api/record` | ✓ | `{"on","file","frames","dropped","discarded","offered","free_slots","max_write_ms","bytes","reason"}`: the state of the `.slr` recording (see [slr-format.md](slr-format.md)); `frames` and `bytes` count what was appended, which runs ahead of the file until the next sync; once the recording has ended they are what the file got unless `reason` is `write error`; then `bytes` counts what `write()` took, the file can hold less (its last sync or close failed, as when the card is pulled), and `frames` can be fewer than the whole frames in the file |
| `PUT /api/record` | ✓ | `{"on": true, "name": "<name>.slr"?}` starts recording the controller's pixel frames to the SD card (no name: the lowest unused `rec0001.slr` .. `rec9999.slr`); `{"on": false}` stops it. Answers the state as `GET` does. Errors: 400 (`on: boolean, name: <name>.slr`, or `bad file name`), 409 (`demo mode is on`, `file exists or in use`, `busy: recording or playback in progress`), 500 (`cannot create the file`, `recording did not stop in time`, `interrupted upload not recovered`: see the `~upload.jnl` paragraph below), 503 (`no SD card`, `recording unavailable`, `not enough memory to record`) |
| `GET /api/playback` | ✓ | `{"on","file","loop","frames","loops","reason","autoplay"}`: the state of the playback of a `.slr` file; `reason` says why it ended or why the last start failed |
| `PUT /api/playback` | ✓ | Any subset of `{"on": bool, "name": "<name>.slr", "loop": bool (default true), "autoplay": "<name>.slr" or ""}`. `on: true` needs `name`, plays it with its recorded timing, turns demo mode off and the LED output on; another file replaces the one playing. `autoplay` is the start-up recording (played at boot unless demo mode is on, and by a 1–5 s button press). `{"on": false}` stops. Answers the state as `GET` does. Errors: 400 (`on: boolean, name: <name>.slr, loop: boolean, autoplay: <name>.slr or ""`, `name: <name>.slr`, `bad file name`, `bad autoplay name`, `not a playable .slr file`), 404 (`no such file`), 409 (`recording in progress`, `recording is for <strips> x <leds> <RGB\|RGBW>, the strips are ...`), 500 (`saving failed`, `player not responding`), 503 (`no SD card`, `playback unavailable`, `not enough memory to play`) |
| `GET /api/sd` | ✓ | `{"files":[{"name","dir","size"}],"total","free"}` |
| `GET /api/sd/<name>` | ✓ | File download |
| `PUT /api/sd/<name>` | ✓ | Raw body upload (written to a temporary file, then renamed). Limit `CONFIG_FW_SD_MAX_UPLOAD_KB` |
| `DELETE /api/sd/<name>` | ✓ | Delete |

SD file names must be 1–64 characters of `[A-Za-z0-9._-]` with no leading dot,
and only the card's root directory is reachable. Without a card, these calls
answer 503. `DELETE` and `PUT /api/sd/<name>` answer 409 `file in use` for a
file being recorded or played (in any letter case); downloading it while it records
returns the data up to its last sync (about a second behind). A restart or factory reset during
a transfer ends it: a download is cut off (the chunked response never
completes), and an upload fails and leaves the old file, or the new one if it
was already being swapped in (that upload normally still answers 200).
`PUT` onto a folder answers 409 `not a file` (folders come only from a PC).
A replace is journalled in the hidden `~upload.jnl`: after a power cut during
it, the next start leaves either the old or the new file under its name. If
that cannot be finished, the log says `interrupted upload NOT recovered`,
and uploads, `DELETE` and starting a recording answer 500 `interrupted upload not recovered` until
the card has been checked on a PC (`chkdsk` or `fsck.vfat`) and its `~upload.*` files
deleted (a delete could free space a hidden copy still uses).
An upload that answered 500 `rename failed` may leave its replace unsettled;
until the next upload or `DELETE` (or a restart) finishes it, starting a
recording answers 500 `interrupted upload not recovered`: the recording could
take the name the old file must get back.
A `~upload.old` folder (only a PC can create one) makes every replace of an
existing file answer 500 `rename failed` until it is removed.

```sh
T=$(curl -s -X POST http://shieldled-xxxxxxxxxxxx.local/api/login \
      -H 'Content-Type: application/json' -d '{"password":"..."}' | jq -r .token)
curl -X PUT http://shieldled-xxxxxxxxxxxx.local/api/demo -H "Authorization: Bearer $T" \
     -H 'Content-Type: application/json' -d '{"on":true,"effect":1,"speed":120}'
```
