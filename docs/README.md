# ShieldLED S3 firmware documentation

| Page | Contents |
|---|---|
| [Build and flash](build.md) | Requirements, compiling with Docker or a local ESP-IDF, configuration, flashing |
| [Making a release](release.md) | Version number, changelog, tag |
| [Hardware](hardware.md) | Pins, LED outputs, user button, status LED, OLED, SD card |
| [Other boards](other-boards.md) | Which ESP32-S3 boards run the firmware, building and wiring for them |
| [Provisioning](provisioning.md) | The setup network and portal, what is stored |
| [Demo effects](demo-effects.md) | The built-in effects and their speed |
| [LED output engine](led-engine.md) | LCD_CAM + GDMA, WS281x timing, DMA buffers |
| [Frame memory layout](frame-layout.md) | A pixel frame from the network to the data lines, byte by byte |
| [SLR recordings](slr-format.md) | The .slr file format: header, records, end of data |
| [RAM layout](memory.md) | Internal RAM and PSRAM use, buffers, tasks and stacks |
| [Flash layout and partitions](partitions.md) | Partition table, NVS namespaces and keys, factory reset, production layouts |
| [ShieldNet](shieldnet.md) | Socket, mDNS, geometry, buffer sizing, tasks |
| [HTTP API](http-api.md) | Endpoints, authentication, body limits |
| [Security and production](security.md) | Security notes and the production checklist |

## Source layout

```
main/app_main.c     boot: setup mode or station mode
main/board.h        pins
main/config.c       NVS: settings, Wi-Fi, k_dev + device_id, password hash
main/wifi_pass.h    Wi-Fi password rule for config.c and portal.c (host-tested)
main/net.c          SoftAP (+DHCP captive URI) and station with reconnect
main/portal.c       provisioning HTTP + captive DNS
main/dns_server.c   captive DNS socket task (from the Espressif captive_portal example)
main/dns_reply.c    captive DNS reply builder (BlackShield rewrite, Apache-2.0, host-tested)
main/sn_server.c    ShieldNet device: rx/agent tasks, ops table, mDNS (start-up host-tested)
main/leds.c         4 outputs over LCD_CAM + GDMA: render task, frame buffer, OE
main/leds_tail.h    frame length rules: black out LEDs past a shorter layout (host-tested)
main/effects.c      demo effects
main/http_api.c     station HTTP API; auth.c sessions; http_util.c helpers
main/auth_throttle.h  login throttle: per client address, shared budget (host-tested)
main/host_check.h   Host and Origin rules against DNS rebinding (host-tested)
main/button.c, status_led.c, sd_card.c, oled.c
main/button_gesture.h  user button gestures (host-tested)
main/sd_replace.c   SD upload replace: journalled swap, recovered at mount (host-tested)
main/slr_files.c    which .slr files are open (recorder, player), shared by the file API
main/slr_rec.c      records the controller's frames to a .slr file on the SD card (host-tested)
main/slr_play.c     plays .slr files from the SD card as the third LED source
main/www/           provision.html, index.html (embedded)
components/shieldnet/  libshieldnet submodule + IDF component
components/slr/        .slr record codec library (portable C, also built on the host)
tools/torture.py    soak test: random full frames at a fixed rate, logs board health to CSV
tools/frame_sizes.py  oversized, malformed and truncated pixel frames against a board
tools/slr.py        .slr reference reader/writer: info, verify, extract, synth
tools/test_*.py     host tests (make host-test): test_slr.py, test_sd_replace.py,
                    test_slr_rec.py, test_leds_tail.py, test_dns.py,
                    test_auth_throttle.py, test_host_check.py, test_boot_path.py,
                    test_sn_server.py, test_provisioning.py,
                    test_button_gesture.py
tools/*_check.c     their C harnesses, built with ASan/UBSan: slr_check.c,
                    sd_replace_check.c, slr_rec_check.c, leds_tail_check.c,
                    dns_check.c,
                    auth_throttle_check.c, host_check_check.c,
                    sn_server_check.c, wifi_pass_check.c, button_gesture_check.c
```
