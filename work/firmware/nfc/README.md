# NFC preparation — isolated, not active on Box 1

Prepared 27 September 2026. **No firmware was flashed and no wiring changed.**

The purchased listing description is consistent with an **RC522/MFRC522**
13.56 MHz SPI reader. The module marking/photo/order link must confirm that;
this is not enough evidence to instruct physical connections yet.

## What is implemented

- `PipNfc.h`: allocation-free selector for at most 16 approved card mappings.
- UID support: 4, 7 or 10 bytes; exact length and leading zeroes preserved.
- One source-box identity; mappings supplied by authenticated server config.
- Opaque route IDs for either Telegram recipients/groups or other boxes.
- 60-second selection; unknown/offline/stale cards clear prior selection.
- A recording freezes its recipient. A later scan cannot change it.
- Adult-authorized enrollment window, maximum two minutes, single capture.
  A captured card is only a report; it never grants itself a route.
- Config revision checking, duplicate-card rejection and a five-minute lease.
- `PipMfrc522Reader.h`: optional UID reader, disabled by default. No pins chosen
  automatically. It uses the existing global SPI object and does not reinit it.

## Parent setup experience

1. Parent opens authenticated setup (initially bot buttons; later companion app).
2. Choose the box and an already approved friend/relative/group.
3. Choose **Assign card**, then tap a blank/labeled card on the box.
4. Box reports the card UID with the one-time enrollment session.
5. Server validates owner, source box, expiry, approved route and single use.
6. Server publishes a newer mapping configuration. Box loads it and speaks the
   recipient's name (name-audio integration is still required).

Cards need not be written. They contain neither secrets nor phone numbers. UID
copying is possible; treat a card as a selector, never an identity credential.

## Integration contract — still to implement

There are no NFC endpoints or NFC firmware hooks in the deployed system yet.
The core's `installTrustedConfig` and `openAuthorizedEnrollment` names describe
what the caller must have verified; these methods do **not** authenticate data.

Main-task integration order:

1. Load authenticated config bound to this device; never trust raw SD config or
   card payload as authority. Verify integrity/source and relay permissions.
2. When idle, poll reader and call `Router::scan`. Playback/recording owns audio.
3. On `Selected`, speak a stored recipient label; on Unknown/Offline, error cue.
4. Before microphone starts, call `beginMessage` and persist `MessageRoute` with
   a random message ID. Record to a temporary file, finalize WAV, then commit a
   versioned outbox manifest and audio together with recovery on power loss.
5. Call `endMessage(true)` only when the durable outbox commit succeeded. This
   consumes the card selection; retries retain that message's frozen route.
   This deliberately consumes at **queue acceptance**, rather than remote send,
   so the same selection cannot accidentally apply to a second recording while
   an upload is pending. Show an audible "saved" then "sent" distinction.
6. Upload includes route ID plus source authentication. Relay verifies current
   membership and revocation on every attempt. A rejected/revoked route stays
   failed/pending; do not fall back to a different recipient.
7. Retry enrollment reports using the same session; server consumes once.
   Reload approved config only after server confirmation.

Default-recipient behavior is deliberately outside this core. A later unified
build can explicitly offer a home/default contact, but must not silently use
it after an unknown/expired card. The existing two firmware variants continue
to use their current single destination until the unified build is integrated.

### Threading and memory

Call core/reader on the main task; no SD, SPI, codec or reader calls from the
input task. All state is fixed-size; no dynamic allocation. Do not poll NFC
inside Opus conversion if that would concurrently touch SD. Current firmware
can spend seconds preparing audio, so prompt card recognition will require a
cooperative scheduler/bus lock and bench validation before a polished product.

### Reader and wiring gate

Current SD: clock GPIO18, MISO19, MOSI23, CS17. An MFRC522 can use those three SPI
signals with its own CS and reset; **GPIO21/22 are candidates only** (unused in
the current map, neither is a classic ESP32 boot-strapping pin). No breadboard
coordinates are assigned. Confirm the actual reader board, terminal access,
voltage markings and separate chip-select/reset before wiring. RC522 `SDA`
often means SPI chip select, not an I²C data connection.

The reader needs a verified **3.3 V** supply/logic. It must not share the SD
module's **5 V VCC** merely because they share SPI. Some cheap SD level-shifter
boards do not release MISO reliably; actual SD/NFC coexistence must be tested.
Initialize both CS lines inactive before shared SPI use, serialize access and
honor each device's transaction settings. Pull-ups and reset startup behavior
need checking on the physical module.

MFRC522 is a card-reader option, not a promise of phone tap-to-pair, Apple Wallet
or general NFC support. Use known compatible ISO14443A cards. The optional
adapter uses the `miguelbalboa/rfid` API; its maintainer describes the library
as feature-frozen and points to MFRC522v2 for further development. This small
adapter is replaceable; a production dependency choice is still required.

## Reproduce host checks

From project root:

```sh
clang++ -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined work/firmware/nfc/host_checks.cpp -o /tmp/pipbox-nfc-checks
/tmp/pipbox-nfc-checks
```

Compile checks cannot prove card range, reader voltage, bus coexistence, SD
integrity, latency, spoken name feedback or end-to-end routing.

The optional adapter was separately compiled for the installed ESP32 Arduino
core with upstream MFRC522 **1.4.12** in a temporary directory. It used 262,756
bytes of flash and 22,220 bytes global RAM. Its compile-only sketch was not
uploaded. No dependency was installed into either active firmware build.

## Primary references checked 27 September 2026

- [NXP MFRC522 data sheet](https://www.nxp.com/docs/en/data-sheet/MFRC522.pdf).
- [MFRC522 library support, limitations and SPI pin labels](https://github.com/miguelbalboa/rfid).
- [MFRC522 API](https://github.com/miguelbalboa/rfid/blob/master/src/MFRC522.h).
- [Espressif ESP32 data sheet, GPIO and strapping](https://www.espressif.com/sites/default/files/documentation/esp32_datasheet_en.pdf).
- [Espressif SPI bus/device ownership](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/peripherals/spi_master.html).
