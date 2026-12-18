# Security policy

This firmware makes the reference board a ShieldNet device: it holds the
board's key, joins your Wi-Fi network and serves a control page and an HTTP API,
so we treat a weakness in it as a security issue. Thank you for reporting one
responsibly.

## Reporting a vulnerability

**Do not open a public issue, pull request or discussion for a vulnerability.**
Report it privately through GitHub's private vulnerability reporting: open the
repository's **Security** tab and choose **Report a vulnerability**. Only the
maintainers see the report, and we can discuss it, prepare a fix and publish an
advisory there before the details become public.

Please include:

- the affected version (release tag or commit), the build options if you changed
  any, and the component or file;
- what an attacker can do, and from where (on the LAN, in range of the setup
  network, as a controller without the PSK, with physical access, ...);
- the steps, input or proof of concept that reproduces it;
- the impact as you understand it, and any fix you suggest.

We aim to acknowledge a report within a few working days, to keep you informed
while we investigate and fix it, and to credit you in the advisory unless you
prefer otherwise. Please give us a reasonable time to release a fix before
disclosing the issue publicly.

## Scope

In scope: the code in this repository, in particular

- the setup network and setup page, and how provisioning stores the key, the
  Wi-Fi credentials and the admin password;
- the control page and the HTTP API: login, sessions, the throttle, and the
  handling of every request;
- the ShieldNet device: how the firmware uses libshieldnet, and the commands and
  frames it accepts;
- the SD card and recording parsers, and the button and OLED handling where
  they affect any of the above.

Out of scope:

- weaknesses in libshieldnet, reported to
  [libshieldnet](https://github.com/shieldled/libshieldnet), and in the protocol
  itself, reported to
  [shieldnet-protocol](https://github.com/shieldled/shieldnet-protocol) (report
  them there the same way);
- vulnerabilities in ESP-IDF and other dependencies, unless this repository uses
  them unsafely (report those upstream);
- the limitations already documented in
  [docs/security.md](docs/security.md), such as plain HTTP on the LAN, flash and
  NVS not encrypted by default, and the 8-digit setup network password, unless
  you find a way past them that the document does not describe;
- denial of service by flooding the network;
- attacks that need the PSK, or the admin password.

## Supported versions

Security fixes go into the `master` branch and the next release.
