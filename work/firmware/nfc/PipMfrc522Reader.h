#pragma once
#include "PipNfc.h"
// Disabled unless a separate experimental build explicitly opts in.
#ifndef PIPBOX_ENABLE_MFRC522
#define PIPBOX_ENABLE_MFRC522 0
#endif
#if PIPBOX_ENABLE_MFRC522
#include <Arduino.h>
#include <SPI.h>
#include <MFRC522.h>

namespace pip { namespace nfc {
// Caller owns global SPI initialization and SD/NFC serialization. This reader
// MUST NOT run on the input task or while another task uses the shared SPI bus.
// This is an optional UID adapter, not a general phone-NFC pairing interface.
class Mfrc522Reader {
 public:
  Mfrc522Reader(uint8_t chipSelect, uint8_t reset, uint8_t sdChipSelect)
      : reader_(chipSelect, reset), cs_(chipSelect), rst_(reset), sdCs_(sdChipSelect) {}
  bool beginAfterSharedSpi() {
    // Pin allocation must be supplied from the verified hardware map.
    if (cs_ == rst_ || cs_ == sdCs_ || rst_ == sdCs_) return false;
    pinMode(sdCs_, OUTPUT); digitalWrite(sdCs_, HIGH);
    pinMode(cs_, OUTPUT); digitalWrite(cs_, HIGH);
    reader_.PCD_Init();
    const uint8_t version = reader_.PCD_ReadRegister(MFRC522::VersionReg);
    ready_ = version != 0 && version != 0xff;
    return ready_; // Reachable chip, not a complete module/card acceptance test.
  }
  bool readNewUid(Uid &uid) {
    if (!ready_ || !reader_.PICC_IsNewCardPresent() || !reader_.PICC_ReadCardSerial()) return false;
    Uid result;
    result.size = reader_.uid.size;
    if (result.valid()) memcpy(result.bytes, reader_.uid.uidByte, result.size);
    reader_.PICC_HaltA(); reader_.PCD_StopCrypto1();
    if (!result.valid()) return false;
    uid = result; return true;
  }
 private:
  MFRC522 reader_;
  uint8_t cs_, rst_, sdCs_;
  bool ready_ = false;
};
}}
#endif
