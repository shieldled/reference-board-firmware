# Making a release

A release is one commit on `master` that sets the version, and an annotated
tag `vX.Y.Z` on that commit. The version shows in `GET /api/status` and on the
setup page (`firmware`, from `esp_app_get_description()->version`).

## Version numbers

`X.Y.Z`, semantic versioning:

- `X`: a change an existing client or controller must follow (an HTTP API
  field removed or made required, a ShieldNet protocol change, NVS data that
  needs a factory reset).
- `Y`: new behaviour, nothing existing breaks.
- `Z`: fixes only.

## Steps

1. Start from an up-to-date `master` with a clean tree:

   ```sh
   git checkout master
   git pull --ff-only
   git status --short        # prints nothing
   ```

2. Check that it builds and the host tests pass:

   ```sh
   make docker-build         # ends with "Project build complete", no warnings
   make host-test            # ends with "OK"
   ```

   Flash a board and check at least: setup from the portal, login, a change of
   the LED settings, the demo effects (button press), and a ShieldNet stream
   from the controller.

3. In [CHANGELOG.md](../CHANGELOG.md), rename the `Unreleased` heading to the
   new version and today's date, and add a new empty `Unreleased` heading above
   it:

   ```markdown
   ## Unreleased

   ## 1.1.0 - 2027-01-15
   ```

   Every entry is written for someone running the board, not for developers.
   Name every change a client must follow under **Changed** first.

4. Set the version in `CMakeLists.txt`:

   ```cmake
   set(PROJECT_VER "1.1.0")
   ```

5. Build again and check the version the build reports:

   ```sh
   make docker-build 2>&1 | grep 'App "shieldled_s3" version'
   # -- App "shieldled_s3" version: 1.1.0
   ```

6. Commit the two files together:

   ```sh
   git add CHANGELOG.md CMakeLists.txt
   git commit -m "Firmware 1.1.0"
   ```

7. Tag that commit, then push the branch and the tag:

   ```sh
   git tag -a v1.1.0 -m "ShieldLED S3 firmware 1.1.0"
   git push origin master
   git push origin v1.1.0
   ```

   Do not move or delete a tag that has been pushed: if the release is wrong,
   fix it on `master` and release the next `Z`.

8. Make the SBOM (SPDX 2.2 JSON) of that build:

   ```sh
   make docker-sbom          # writes build/shieldled_s3.spdx.json
   ```

   It lists every package in the image with its version, licence and supplier.
   Licences come from the `sbom.yml` files (repository root, `main/`,
   `components/shieldnet/`, `components/slr/`) and the `sbom-*` keys in
   `.gitmodules`; update them when a component or its licence changes.

9. Hand out, together:

   - `build/shieldled_s3.bin` from step 5 (with
     `build/bootloader/bootloader.bin` and
     `build/partition_table/partition-table.bin` for a first flash; see
     [Build and flash](build.md#flash));
   - `build/shieldled_s3.spdx.json` from step 8;
   - `LICENSE` and `NOTICE` (the BSD-2-Clause font licence asks for its
     notice to go with the binary).

## Licence headers

Every source file starts with an SPDX header, in the style of the file
around it:

```c
/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
```

A file taken from elsewhere keeps its own copyright and licence (for example
`main/font5x7.h`, BSD-2-Clause) and is listed in `NOTICE`.

## Between releases

Each change that a user or a client would notice adds a line under
`Unreleased` in `CHANGELOG.md` in the same commit or merge. `PROJECT_VER`
keeps the last released version until the next release commit.
