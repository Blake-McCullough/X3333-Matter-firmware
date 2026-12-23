# CozyLife single-channel LED controller (ESP32-C3) Matter firmware

For the board with a DOIT ESPC3-05 N4 module where only the **C** output is fitted. Separate from the X3333 firmware: never flash one on the other.

- Matter dimmable light on IO6 (traced from board photos; verify on hardware).
- Restores on/off and brightness after a power cut. Factory reset: power on 5 times, under 10 seconds each.
- The board button is unused because it appears to share IO18 with USB D-.
- First flash (erases the original firmware, so back it up first):
  `esptool --chip esp32c3 --port COMx write_flash 0x0 cozylife-c3-full.bin`
- Later updates: use `cozylife-c3.ota` with a Matter OTA provider. Product ID is 0x8001 so it is never confused with the X3333 (0x8000).
- Uses Matter test credentials. Default pairing code: 3497-011-2332.
