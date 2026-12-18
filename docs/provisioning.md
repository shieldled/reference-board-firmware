# Provisioning

On first boot, or after a factory reset, the board opens the access point
**`ShieldLED-XXXX`**.

- The AP uses WPA2/WPA3 mixed mode with a random 8-digit password generated for
  that unit. The password is printed on the serial console at every boot in
  setup mode and shown on the OLED.
- Join the AP and the setup page opens as a captive portal. If it does not, go
  to `http://192.168.4.1/`.

The page shows the device ID and the firmware version. The form asks for:

- the Wi-Fi network and its password. Nearby networks are listed when the page
  opens; for a hidden network, type its name.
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

The same flow as an API call:

```sh
curl -X POST http://192.168.4.1/api/provision -H 'Content-Type: application/json' \
  -d '{"ssid":"MyWiFi","wifi_password":"...","psk":"<64 hex>","label":"Stage left","admin_password":"..."}'
```

The setup page does not test the network. If the SSID or password is
wrong, the board keeps trying it and cannot be reached: hold the button for
5 s (factory reset) and set it up again. A later change with
`PUT /api/wifi` or the control page's Wi-Fi card is tested instead: see
[HTTP API](http-api.md).
