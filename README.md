# X3333 / GL-C-211WL experimental Matter firmware

Experimental application-only firmware for the original ESP32 (4 MB), analog RGB and two independent single-color 12–24 V LED loads.
Not a certified Matter product or a tested replacement for the controller's original firmware.

## Start the GitHub build from CachyOS

Extract this ZIP, open a terminal in the extracted project directory, then:

```sh
# Install only if gh is missing:
sudo pacman -S --needed github-cli git
gh auth login
git init -b main
git add .
git commit -m "Initial experimental X3333 Matter firmware"
gh repo create x3333-matter --private --source=. --remote=origin --push
```

Choose github.com, HTTPS, web browser login. If prompted about adding Git credentials, allow GitHub CLI to authenticate Git. If Git has no author identity, configure it using your usual name and GitHub email address. The repo is private. Choose another name if it already exists. GitHub-hosted Actions use your account's available Actions allowance; check your billing settings before starting a build if your included allowance is exhausted.

The main branch push starts the workflow. Open the repository's **Actions** tab, select **Build experimental X3333 OTA firmware**, select its latest run. If no run starts, use **Run workflow**. After a green run, download the **x3333-matter-EXPERIMENTAL** artifact. It contains `x3333-matter.bin` (raw application for WLED), `x3333-matter.ota` (Matter OTA provider image), checksums and safety notes. A red run means there is no approved build artifact; share the failed step/log for troubleshooting.

## Hardware and constraints

- Classic ESP32; RGB endpoint 1: GPIO19 red, GPIO18 green, GPIO17 blue. Endpoint 2: GPIO16 (C), endpoint 3: GPIO4 (W). All use the board's existing low-side PWM MOSFETs and share V+.
- Connect each single-color strip's positive to V+ and negative to its own C or W terminal. Match all strip voltages to the controller supply; observe the board's per-channel, total and input connector ratings.
- Standard WLED 4MB/1MB-FS layout assumed: two 0x180000-byte application slots. This is not a confirmed partition dump of the Gledopto board. NVS is shared with WLED and may have insufficient space.
- Uses Espressif Matter SDK release/v1.4 pinned to a commit, IDF v5.4.1. Supports one Matter extended-color light and two independently dimmable lights; RGB white/color-temperature is approximated by RGB mixing, not independent white LEDs.
- The project uses **test** Matter attestation and standard example commissioning data (setup passcode 20202021, discriminator 3840). Not a production credential set; Apple Home may reject test credentials. Do not deploy where untrusted users can attempt commissioning. Pairing behavior and generated setup codes need hardware verification.
- Attempts to return to prior WLED app after 15 minutes if uncommissioned, only if it identifies WLED in the other application slot and starts the Matter event loop successfully. A boot failure, erased storage, shared NVS changes, different bootloader behavior, or unrecognized WLED app description can defeat fallback. GPIO mapping and PWM polarity should be confirmed in WLED first.
- No built-in WLED-style web update page once Matter is installed. Matter OTA is enabled but hardware OTA has not been tested. USB-UART recovery with IO0 and EN is strongly recommended before any experimental flash.

## Do not flash until recovery is verified

Back up WLED presets/configuration via its Security settings. Securely keep a full 4MB UART readout, which may contain Wi-Fi credentials, and test read-only UART access. Confirm the actual partition table and that it fits the binary. Disconnect LED load initially. Do not flash a bootloader, partition table, merged factory image or Matter .ota container through WLED. The build validates only format and estimated size; the original bootloader, NVS compatibility and actual hardware remain unverified.

Once the above is verified, OTA upload is via WLED Config > Security & Updates > Manual OTA Update. Only the app binary from a successful run is intended for that upload. Do not assume a successful compilation alone makes it safe. Keep the existing app and recovery tools available.

## Test status

Host-side RGB conversion and PWM mapping tests can be run with:
```sh
g++ -std=c++17 -Wall -Wextra tests/color_test.cpp -o /tmp/color_test
/tmp/color_test
```
Version 0.1.0 compiled and the owner reported successful WLED OTA and Apple Home commissioning. Version 0.2.0 adds C and W endpoints without intentionally changing the original RGB endpoint or Matter identity. Version 0.2.1 restores each light's previous on/off state, brightness and color after a power cut, and turns lights on at their last brightness. Brightness and color are saved about 3 seconds after a change. Native Matter OTA, the new endpoints and power-cut restore require hardware verification.

## Upgrading an already commissioned Matter controller

Use the `x3333-matter.ota` artifact from a successful v0.2.1 build with a compatible Matter OTA provider on a commissioned fabric. It has the same test VID/PID (0xFFF1/0x8000) and increments the software version number to 3 (v0.1.0 was 1, v0.2.0 was 2). Do not send the raw application binary to a Matter OTA provider.

Keep your existing Apple Home pairing when adding a second commissioning fabric. After the update, Apple Home may need to rediscover the additional endpoints; avoid factory resetting unless necessary and recovery is available. The second OTA app slot (previously WLED) may be overwritten by the new firmware. Do not count on WLED fallback.

