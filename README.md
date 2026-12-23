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
- Uses Espressif Matter SDK release/v1.4 pinned to a commit, IDF v5.4.1. Supports one Matter extended-color light and two independently dimmable lights; RGB white/color-temperature is approximated by RGB mixing, not independent white LEDs. Color accuracy depends on LED chromaticities that have not been measured.
- The project uses **test** Matter attestation and standard example commissioning data (setup passcode 20202021, discriminator 3840). Not a production credential set; Apple Home may reject test credentials. Do not deploy where untrusted users can attempt commissioning. Pairing behavior and generated setup codes need hardware verification.
- Attempts to return to prior WLED app after 15 minutes if uncommissioned, only if it identifies WLED in the other application slot and starts the Matter event loop successfully. A boot failure, erased storage, shared NVS changes, different bootloader behavior, or unrecognized WLED app description can defeat fallback. GPIO mapping and PWM polarity should be confirmed in WLED first.
- Updates: local web page (v0.2.2 onwards) or Matter OTA. The owner installed v0.2.1 over Matter OTA. USB-UART recovery with IO0 and EN is strongly recommended before any experimental flash.

## Do not flash until recovery is verified

Back up WLED presets/configuration via its Security settings. Securely keep a full 4MB UART readout, which may contain Wi-Fi credentials, and test read-only UART access. Confirm the actual partition table and that it fits the binary. Disconnect LED load initially. Do not flash a bootloader, partition table, merged factory image or Matter .ota container through WLED. The build validates only format and estimated size; the original bootloader, NVS compatibility and actual hardware remain unverified.

Once the above is verified, OTA upload is via WLED Config > Security & Updates > Manual OTA Update. Only the app binary from a successful run is intended for that upload. Do not assume a successful compilation alone makes it safe. Keep the existing app and recovery tools available.

## Local web interface (v0.2.2)

Open `http://<controller-ip>/` on the same network. It starts once the controller is paired and on Wi-Fi.

1. **First visit:** turn the controller off and on, then create a password within 10 minutes. After a software update alone the setup form stays closed, because it needs a real power-on.
2. **Forgotten password:** power on 3 times, under 10 seconds each, then leave it on. This clears only the web password.
3. **Factory reset:** power on 5 times, under 10 seconds each. Crashes and software restarts no longer count.

It controls all three lights, calibrates color, sets startup behavior, shows diagnostics and installs updates (`x3333-matter.bin`, not `.ota`). It is plain HTTP: the password and session cross your network unencrypted, so do not reuse an important password or expose the page to the internet.

### Matching strips

Start with **Show white at full**, lower the stronger channels until white looks right, then save. **Match other strips and bulbs** treats hue/saturation as sRGB instead of the strip's own range. The default LED primaries are typical values, not measurements, so set them from a datasheet or color meter for a real match. Compare strips by eye under the same conditions.

## What changed in v0.2.2

| Area | Finding in v0.2.1 / the pinned SDK | Change |
|---|---|---|
| Color picker snapping | The SDK updates only the active mode's attributes. After a hue/saturation command, CurrentX/Y still described the old color, and vice versa. | 400 ms after a color settles, all color attributes are reported for one color. Reports do not re-enter the update callback and stay out of SDK transitions. |
| Edge colors | sRGB primaries were assumed and negative channels clipped, shifting hue. | Configurable primaries. Unreachable colors move straight towards white, keeping hue. The requested value stays reported, so the picker does not move. |
| Hue accuracy | HSV was used as linear light, so orange looked yellow. | The wheel is decoded with the sRGB curve. **Mixed colors look different from v0.2.1.** |
| Wi-Fi | Modem sleep was left on, which can miss multicast discovery. | Turned off after Bluetooth is released. Doing it earlier aborts the ESP32 radio driver. |
| Reconnecting | The SDK stops retrying if one `esp_wifi_connect()` call fails. Saved credentials use the first access point found. | Station restart after 2 minutes offline, preferring the strongest access point. Restart of the controller only after 30 minutes offline, only with the lights off, backing off to 8 hours. |
| Pairing loss | The 5-boot factory reset also counted crashes. | Only real power-ons count. |
| Deadlock | None detected. | Restart if the Matter thread stops for 2 minutes. |

Nothing in recovery erases Matter fabrics or Wi-Fi credentials.

### Updates and rollback

Uploads are checked before flash is touched (ESP32 chip, application image, X3333 project, slot size), written only to the inactive slot, and verified in full before the boot slot changes. The bootloader and partition table are never written. No bootloader rollback is assumed: a new version that crashes three times within its first minute hands back to the previous X3333 firmware by itself, but an image that fails before the application starts needs USB-UART recovery.

### Diagnosing "Updating" and "No Response"

These changes address plausible firmware causes. The actual cause has not been established. When it happens, open **System > Copy diagnostics** and check:

- **Page does not load:** Wi-Fi or network problem (signal, client isolation, different VLAN).
- **Page loads, Wi-Fi drops rising:** radio or access point. The last reason is the ESP-IDF `wifi_err_reason_t` number.
- **Page loads, no drops, but Home fails:** discovery. Check that a `fe80:` address is listed, and multicast/mDNS filtering on UniFi.
- **Started: crash / watchdog, or low memory:** firmware fault. Please report it with the diagnostics.

Without a home hub the iPhone reconnects by itself each time Home opens, so a short "Updating" is expected.

## Test status

Host tests cover independent outputs, color round trips, gamut mapping, calibration, dimming curves, startup behavior, settings validation and update-file checks:
```sh
g++ -std=c++17 -Wall -Wextra tests/host_test.cpp -o /tmp/host_test && /tmp/host_test
```
The web page was exercised in a desktop browser at phone size against a mock controller. **v0.2.2 has not been run on hardware.** Not yet verified on a real controller: Apple Home color behavior, Wi-Fi reliability, memory headroom with the web server running, web update, rollback and startup options.

Owner-reported so far: v0.1.0 installed from WLED and paired with Apple Home; v0.2.1 installed over Matter OTA with all three endpoints present.

## Upgrading an already commissioned Matter controller

Use the `x3333-matter.ota` artifact from a successful v0.2.2 build with a compatible Matter OTA provider on a commissioned fabric. It has the same test VID/PID (0xFFF1/0x8000) and increments the software version number to 4 (v0.1.0 was 1, v0.2.0 was 2, v0.2.1 was 3). Do not send the raw application binary to a Matter OTA provider.

Keep your existing Apple Home pairing when adding a second commissioning fabric. After the update, Apple Home may need to rediscover the additional endpoints; avoid factory resetting unless necessary and recovery is available. The second OTA app slot (previously WLED) may be overwritten by the new firmware. Do not count on WLED fallback.

From v0.2.2 onwards, the local web page is the simpler way to update.
