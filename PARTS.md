# Parts list

Prices vary; all are common hobby modules.

| Part | Notes |
|---|---|
| ESP32 dev board (ESP32-WROOM-32, no PSRAM) with a 30-pin terminal adapter | Main controller |
| I2S MEMS microphone (e.g. INMP441) | Records the reply |
| MAX98357A I2S amplifier | Drives the speaker. GAIN pin: floating 9 dB, GND 12 dB, VIN 6 dB |
| Speaker, 4 Ω, 3 W | |
| SPI microSD reader with 5 V supply and level conversion + microSD card | Stores notes. Needs 5 V on VCC |
| Momentary push button | Tap to play, hold to record |
| LEDs: green (status), blue (new note), red (recording) + 220 Ω resistors | |
| Half-size breadboard and jumper wires | |
| USB cable and a 5 V USB power supply | |

Not included: an enclosure. The prototype is a bare breadboard, not
child-safe, and has no safety certification.
