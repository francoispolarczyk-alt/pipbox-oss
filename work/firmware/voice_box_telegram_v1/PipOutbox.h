#pragma once
#include <Arduino.h>
#include <SD.h>
#include <string.h>

// Kept identical in the two independently staged Arduino sketches.
namespace pipoutbox {
inline uint16_t u16(const uint8_t *p) { return p[0] | (uint16_t(p[1]) << 8); }
inline uint32_t u32(const uint8_t *p) { return u16(p) | (uint32_t(u16(p+2)) << 16); }
inline bool validHeader(const uint8_t *h, uint32_t size) {
  return size >= 3244 && size <= 960044 && !(size % 2) &&
    !memcmp(h,"RIFF",4) && !memcmp(h+8,"WAVEfmt ",8) &&
    u32(h+4)==size-8 && u32(h+16)==16 && u16(h+20)==1 &&
    u16(h+22)==1 && u32(h+24)==16000 && u32(h+28)==32000 &&
    u16(h+32)==2 && u16(h+34)==16 && !memcmp(h+36,"data",4) &&
    u32(h+40)==size-44;
}
inline bool validFile(const String &path) {
  File file=SD.open(path,FILE_READ); uint8_t header[44];
  bool valid=file && file.read(header,sizeof(header))==sizeof(header) && validHeader(header,file.size());
  file.close(); return valid;
}
inline bool hexId(const String &id) {
  if (id.length()!=32) return false;
  for (size_t i=0;i<32;++i) if (!((id[i]>='0' && id[i]<='9') || (id[i]>='a' && id[i]<='f'))) return false;
  return true;
}
inline String basename(const String &path) { return path.substring(path.lastIndexOf('/')+1); }
inline bool validName(const String &path, const char *prefix, const char *suffix) {
  const String name=basename(path);
  return name.length()==2+32+strlen(suffix) && name.startsWith(prefix) &&
    name.endsWith(suffix) && hexId(name.substring(2,34));
}
inline bool quarantine(const String &path) {
  // Keep bytes for explicit adult recovery. Never silently delete failed audio.
  const String target="/q_"+basename(path).substring(2);
  if (SD.exists(target) || !SD.rename(path,target)) {
    Serial.println("OUTBOX_STORAGE_ERROR: quarantine failed; file retained"); return false;
  }
  Serial.println("OUTBOX_QUARANTINED: incomplete or invalid recording retained for recovery");
  return true;
}
inline void recoverInterruptedRecordings() {
  // Bound startup work; interrupted files never count as sendable outbox items.
  for (unsigned attempt=0;attempt<16;++attempt) {
    File root=SD.open("/"); if (!root) return;
    File entry=root.openNextFile(); String path;
    while (entry) {
      const String name=basename(String(entry.name()));
      if (!entry.isDirectory() && name.startsWith("r_") && name.endsWith(".part")) {
        path="/"+name; entry.close(); break;
      }
      entry.close(); entry=root.openNextFile();
    }
    root.close(); if (path.isEmpty()) return;
    if (validName(path,"r_",".part") && validFile(path)) {
      const String target="/o_"+basename(path).substring(2,34)+".wav";
      if (!SD.exists(target) && SD.rename(path,target)) {
        Serial.println("OUTBOX_RECOVERED: finalized recording restored after restart"); continue;
      }
    }
    if (!quarantine(path)) return;
  }
}
} // namespace pipoutbox
