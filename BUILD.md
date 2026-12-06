# Build and flash

## Firmware

1. Install Arduino CLI (or the Arduino IDE) and the `esp32:esp32` core.
2. Get the Opus library the firmware uses:
   `git clone https://github.com/pschatzmann/codec-opus.git work/libraries/codec-opus`
3. Build: `ARDUINO_CLI=/path/to/arduino-cli python3 work/tools/build_telegram_firmware.py`
   (board `esp32:esp32:esp32`, partition scheme `huge_app`; output in `work/build/telegram/`).
4. Flash the **application** binary only. Do not flash a merged full-flash image:
   it contains a blank NVS partition and erases the saved Wi-Fi and token.
5. Configure Wi-Fi, relay URL and token over USB, see [DEPLOY-YOUR-OWN.md](DEPLOY-YOUR-OWN.md).

USB console: `python3 work/tools/box_console.py --command STATUS1`
(also `POLL1`, `PLAY1`, `CODEC1`). `CODEC1` runs a one-second encode/decode self-check.

## Wiring

See [hardware/prototype-wiring-map.md](hardware/prototype-wiring-map.md) and the
parts in [PARTS.md](PARTS.md). Unplug USB before moving any wire. The SD reader
needs 5 V on VCC.

## Tests

```sh
cd work/relay && npm ci && npm test
clang++ -std=c++17 -Wall -Wextra -Werror work/tests/controls/poll_test.cpp -o /tmp/poll && /tmp/poll
clang++ -std=c++17 -Wall -Wextra -Werror work/tests/controls/controls_test.cpp -o /tmp/controls && /tmp/controls
cd relay-proxy/vercel && npm test
```
