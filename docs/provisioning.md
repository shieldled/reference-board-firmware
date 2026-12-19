# Provisioning

On first boot, or after a factory reset, the board opens the access point
**`ShieldLED-XXXX`**.

- The AP uses WPA2/WPA3 mixed mode with a random 8-digit password generated for
  that unit. The password is printed on the serial console at every boot in
  setup mode and shown on the OLED.
- Join the AP and the setup page opens as a captive portal. If it does not, go
  to `http://192.168.4.1/`.

The page shows the device ID and the firmware version. The form asks for:

- the Wi-Fi network and its password. The password is empty for an open
  network, 8–63 characters, or 64 hex digits. Nearby networks are listed when
  the page opens; for a hidden network, type its name.
- the **ShieldNet PSK**, as 64 hex digits. **Generate** creates a random key in
  the browser, and **Copy** copies it so you can give it to the controller.
  Keep a copy before saving: the device stores only the derived `k_dev` and
  cannot show the PSK again. On plain HTTP some browsers block the clipboard;
  the page then selects the key so you can copy it by hand.
- a label;
- the **admin password** for the HTTP API (8–128 characters).

The device derives `k_dev` from the PSK with `sn_provision_kdev`, for the
`device_id` STA-MAC‖`0000`, and wipes every copy of the PSK before it stores
anything. Only `k_dev` and that `device_id` are kept (transport 3.2). The admin
password is stored as an Argon2id hash. The board then restarts as a station.
The admin password is saved last, and the board counts as set up only once it
is: if saving fails, the page shows the error and the board stays in setup
mode, so submit the form again. An admin password left from before (a
factory reset whose erase did not finish) is erased before anything else is
saved, so it cannot make a half-saved setup count as done.

The same flow as an API call:

```sh
curl -X POST http://192.168.4.1/api/provision -H 'Content-Type: application/json' \
  -d '{"ssid":"MyWiFi","wifi_password":"...","psk":"<64 hex>","label":"Stage left","admin_password":"..."}'
```

Neither the setup page nor a later change with `PUT /api/wifi` or the
control page's Wi-Fi card tests the network: the board keeps trying the
stored network until it gets an address, so a venue's network can be stored
at the bench. If the SSID or password is wrong, the board cannot be reached:
hold the button for 5 s or more, until the status LED flickers fast, then
release it (factory reset), and set the board up again. If the board cannot
start Wi-Fi at all, it stays up without a network and the status LED stays
off (the serial log says why), so the button still works. If the HTTP API
cannot start, the board still joins the network and a ShieldNet controller
can still drive it, but the control page and the API do not answer, or only
some of their requests do (the server started but not every route could be
registered); the serial log says why. Remove power and restore it to try
again.
