# Voice box: current prototype wiring

Updated 2026-09-25. This is the current wiring authority for box one.



## Earlier verified milestones (historical firmware below)

The builder reports that holding the small button, speaking, then releasing it records and plays their voice back perfectly. The recording LED also behaved as expected. The SD reader passed a file write/read check, and a roughly eight-second SD recording played back fully. Internet messaging, the second box and school operation have not been verified.

Running firmware: `work/firmware/voice_box_v1/voice_box_v1.ino`, uploaded 2026-09-25. It supports 30-second SD recordings, a local outbox/inbox, and the internet relay. The box-a Wi-Fi and relay settings were saved over USB without placing passwords or tokens in this project. Its online status and message exchange are not yet confirmed. The previous `voice_sd_record_check.ino` remains the proven offline fallback; Confirmed: that a roughly eight-second recording played back fully with it.

Latest confirmed physical state: USB connected; amplifier VIN jumper restored; one speaker connected. The SD reader passed a file write/read check. The internet firmware was configured and It was previously reported the green LED steady. The queue/blue-LED update compiled and flashed on 2026-09-25; the builder then restored the VIN jumper and USB. Its online queue behavior has not yet been checked. The blue LED startup check and red LED while recording were confirmed under earlier firmware. Unplug USB before changing any wires. The ESP32 sits in its separate 30-pin terminal adapter and occupies no breadboard holes.


## Coordinates and fixed components

On each numbered breadboard row, A–E are connected together; F–J are a separate connected group. Different numbered rows and power rails are separate. Electrical connection does not prove a hole is physically accessible.

| Component | Occupied breadboard holes | Meaning |
|---|---|---|
| Small button | E1, E3, F1, F3 | Tested button placement |
| Green LED | E4, E5 | Long/anode E4; short/cathode E5 |
| 220Ω LED resistor | D5, C6 | Series resistor |
| Microphone left pins | E9, E10, E11 | L/R, WS, SCK |
| Microphone right pins | F9, F10, F11 | GND, VDD, SD |
| Amplifier header | E16–E22 | LRC, BCLK, DIN, GAIN, SD, GND, VIN respectively |

Microphone and amplifier headers and amplifier speaker terminal have been soldered. The amplifier GAIN pin at E19 has no external wire. The green speaker connector points outward in the installed orientation.

## Confirmed adapter-to-breadboard wires

| ESP32 adapter terminal | Breadboard hole | Purpose |
|---|---|---|
| D13 / GPIO13 | D4 | Green service-ready LED in current Telegram firmware |
| GND | D6 | Shared ground |
| D27 / GPIO27 | H3 | Small button input |
| D25 / GPIO25 | A10 | Microphone WS and amplifier LRC |
| D26 / GPIO26 | A11 | Microphone SCK and amplifier BCLK |
| D33 / GPIO33 | H11 | Microphone data output |
| 3V3 | H10 | Microphone power |
| D32 / GPIO32 | B18 | Amplifier audio data input |
| VIN | C22 | Amplifier power |

The adapter pinout shows adapter VIN as the bottom terminal of the left green strip nearest USB-C, with GND immediately above. The right strip ends with 3V3. Never connect adapter VIN to the microphone VDD row 10.

## Confirmed breadboard-to-breadboard jumpers

| First hole | Second hole | Purpose |
|---|---|---|
| E6 | D1 | Button ground |
| H9 | A6 | Microphone ground |
| A9 | B6 | Microphone L/R selects left input channel |
| B10 | B16 | Shared WS/LRC |
| B11 | B17 | Shared SCK/BCLK |
| B21 | J9 | Amplifier ground |
| B20 | B22 | Amplifier SD tied to VIN; selects left output channel |

Rows A6–E6 are completely occupied. B10 and B11 now contain permanent amplifier clock jumpers, not LED probes. B22 contains the SD jumper; C22 contains the amplifier power wire. Do not instruct a second wire into these holes.

## Speaker

One 4Ω, 3W speaker is connected via two male-to-male jumpers between the speaker's female connector and the amplifier's green screw terminal: red speaker lead to +, black speaker lead to −. Neither speaker output is ESP32 ground. These connections are for the bench prototype and need secure mounting/strain relief for school use.

## New-message LED: wired and startup check passed

Blue LED long/anode F24 and short/cathode F25; 220Ω or 330Ω resistor G25–G26; jumper H26–I9 (ground row); ESP32 adapter D14/GPIO14 to breadboard H24. Confirmed: the blue LED lights briefly under the LED-check firmware. Current v4 firmware blinks it slowly only when the next message is prepared locally, and quickly during playback. Ready-only behavior awaits a fresh-message check.

## Recording LED: wired and recording check passed

Red LED long/anode F28 and short/cathode F29; 220Ω or 330Ω resistor G29–G30; breadboard jumper H30–I26 (shared blue-LED ground row); ESP32 adapter **RX2/GPIO16** to breadboard H28. Confirmed: the red LED lights while recording. The initially suggested G9 was physically covered by the microphone and was superseded by I26. The initially suggested D16 terminal does not exist on this adapter; RX2 is the correct terminal label.

## SD reader and reserved pins

The SD reader sits off the breadboard and uses female-to-male jumpers from its soldered header to the ESP32 adapter terminals and power rows. Keep it secure so its pins cannot touch other conductors.

SD reader connections reported complete: reader CS→ESP32 adapter TX2/GPIO17; SCK→D18/GPIO18; MOSI→D23/GPIO23; MISO→D19/GPIO19; VCC→breadboard A22 (the VIN row, linked through C22 to adapter VIN); GND→breadboard J26 (existing ground row through H26→I9). The reader is a blue Heevhas three-pack SD SPI reader with level conversion, whose listing specifies a 4.5–5.5 V supply (5 V typical). The SD-check firmware reported PASS after writing and reading a small file. Do not substitute 3V3 for this reader's VCC.

| Function | Proposed ESP32 GPIO | Status |
|---|---|---|
| Wi-Fi and messaging-service readiness | 13, existing green LED | Service status in current firmware |
| Unread messages | 14, new blue LED | Ready-only slow blink; rapid playback blink implemented in current firmware |
| Recording | GPIO16, labeled RX2 on this adapter; new red LED | Recording light verified |
| SD card SPI | D18/GPIO18 clock, D19/GPIO19 MISO, D23/GPIO23 MOSI, TX2/GPIO17 CS | Connected; test-file write/read PASS. Earlier GPIO4 CS proposal is superseded. |
| Future NFC I2C | 21, 22 | Keep available |

Use the ESP32 onboard power light during the bench prototype. An external power LED can be added for the enclosure later. Every added LED needs its own series resistor. Before issuing new coordinates, check both occupied holes and physical access; distinguish breadboard holes from adapter terminal labels in every instruction.

## Diagnostic history relevant to future work

- A solder bridge from microphone SCK to its gold border prevented clock activity. The LED clock probe failed with the microphone attached and worked with it removed. After the repair, the clock probe and audio recording worked.
- Crackling occurred when the amplifier was powered while microphone-only firmware left amplifier DIN undriven. The controlled tone program and subsequent voice echo program worked. Keep DIN controlled during recording/idle in future firmware.
- During the last uploads, the amplifier power jumper was removed with USB unplugged, then USB was reconnected for upload. After upload, USB was unplugged before restoring the jumper. Record temporary changes explicitly and restore the normal map afterward.
