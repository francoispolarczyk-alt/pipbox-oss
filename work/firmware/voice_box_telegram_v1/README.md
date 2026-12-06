# Telegram ESP32 voice firmware

Records a WAV to SD on button hold, encodes Ogg/Opus on-device and sends it to the
relay for Telegram. Polls the relay for incoming notes, decodes them on-device and
plays them from the SD card on a button tap. No hosted codec is needed.

- Quiet poll every 60 s, 15 s for three minutes after activity. The inbox response
  doubles as the readiness check.
- Blue LED blinks when a decoded note is waiting. Green LED means the relay is
  reachable. Red LED means recording.
- Short tap plays the oldest note, hold records. Holding during playback interrupts it.
- Local chimes are synthesised, no audio assets.

USB commands (115200 baud): `STATUS1`, `POLL1`, `PLAY1`, `CODEC1`, `CLEAR1`, and
`CFG1` (used by `configure_box.py`).

Build and flash: see [../../../BUILD.md](../../../BUILD.md). Do not flash a merged
full-flash image, it erases the stored Wi-Fi and token.

Host tests are in `work/tests/` (see BUILD.md).
