#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// Hardware-independent, allocation-free selector. Not included by live firmware.
// All methods must run on the main task. Transport/authentication/persistence
// belong to the caller; never construct trusted config from card contents.
namespace pip { namespace nfc {
constexpr size_t MaxMappings = 16;
constexpr uint32_t SelectionMs = 60000;
constexpr uint32_t MaxEnrollmentMs = 120000;
enum class Kind : uint8_t { Box = 1, Telegram = 2 };
struct Uid {
  uint8_t bytes[10] = {};
  uint8_t size = 0;
  bool valid() const { return size == 4 || size == 7 || size == 10; }
  bool operator==(const Uid &other) const {
    return valid() && other.valid() && size == other.size &&
           memcmp(bytes, other.bytes, size) == 0;
  }
  // Canonical lower-case hex, preserving leading zeroes and exact UID size.
  bool hex(char (&out)[21]) const {
    out[0] = 0;
    if (!valid()) return false;
    const char *digits = "0123456789abcdef";
    for (size_t i = 0; i < size; ++i) {
      out[i*2] = digits[bytes[i] >> 4]; out[i*2+1] = digits[bytes[i] & 15];
    }
    out[size*2] = 0; return true;
  }
};
// IDs reference server-approved routes. No Telegram chat IDs or device secrets.
inline bool validId(const char (&id)[37]) {
  size_t n = 0;
  while (n < sizeof(id) && id[n]) {
    char c = id[n++];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
          (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
  }
  return n >= 1 && n < sizeof(id);
}
struct Destination {
  Kind kind = Kind::Box;
  char routeId[37] = {};
  bool valid() const {
    return (kind == Kind::Box || kind == Kind::Telegram) && validId(routeId);
  }
};
struct Mapping { Uid uid; Destination destination; };
struct Config {
  char sourceBoxId[37] = {};
  uint32_t revision = 0;
  Mapping mappings[MaxMappings] = {};
  size_t count = 0;
  // A short validity lease limits stale local routing. Relay rechecks on send.
  uint32_t leaseMs = 300000;
};
struct MessageRoute {
  char sourceBoxId[37] = {};
  uint32_t configRevision = 0;
  Destination destination;
};
struct EnrollmentCapture {
  char sourceBoxId[37] = {};
  char sessionId[37] = {};
  Uid uid;
};
enum class Scan { Invalid, Busy, Offline, NeedsConfig, Unknown, Selected, EnrollmentCaptured };

class Router {
 public:
  explicit Router(const char (&source)[37]) {
    if (validId(source)) memcpy(source_, source, sizeof(source_));
  }
  // Call ONLY after TLS/authentication, source-box and owner authorization.
  // Passing this type is not proof of trust. Relay must verify each route again.
  bool installTrustedConfig(const Config &config, uint32_t now) {
    if (busy_ || !validId(source_) || !validId(config.sourceBoxId) ||
        strcmp(source_, config.sourceBoxId) || config.count > MaxMappings ||
        !config.revision || (configured_ && config.revision < config_.revision) ||
        !config.leaseMs || config.leaseMs > 300000) return false;
    for (size_t i = 0; i < config.count; ++i) {
      if (!config.mappings[i].uid.valid() || !config.mappings[i].destination.valid()) return false;
      for (size_t j = 0; j < i; ++j)
        if (config.mappings[i].uid == config.mappings[j].uid) return false;
    }
    // Same-version refresh must contain identical route data: otherwise reject
    // rather than silently changing a previously selected destination.
    if (configured_ && config.revision == config_.revision) {
      if (config.count != config_.count) return false;
      for (size_t i=0; i<config.count; ++i) {
        const Mapping &a=config.mappings[i], &b=config_.mappings[i];
        if (!(a.uid == b.uid) || a.destination.kind != b.destination.kind ||
            strcmp(a.destination.routeId, b.destination.routeId)) return false;
      }
    } else { clearSelection(); enrollment_ = false; }
    config_ = config; configured_ = true; refreshed_ = now; return true;
  }
  // sessionId is an opaque, short-lived server-created enrollment handle.
  // It grants nothing by itself: server validates owner, device, expiry, use.
  bool openAuthorizedEnrollment(const char (&sessionId)[37], uint32_t now,
                                uint32_t durationMs, bool online) {
    if (!online || busy_ || !fresh(now) || !validId(sessionId) ||
        !durationMs || durationMs > MaxEnrollmentMs) return false;
    memcpy(session_, sessionId, sizeof(session_)); enrollment_ = true;
    enrollmentAt_ = now; enrollmentMs_ = durationMs; captured_ = false;
    clearSelection(); return true;
  }
  Scan scan(const Uid &uid, uint32_t now, bool online) {
    if (busy_) return Scan::Busy; // A scan cannot reroute an active recording.
    clearSelection(); // Unknown/offline/expired tags never use prior recipient.
    if (!uid.valid()) return Scan::Invalid;
    if (!online) { enrollment_ = false; return Scan::Offline; }
    if (!fresh(now)) { enrollment_ = false; return Scan::NeedsConfig; }
    if (enrollment_) {
      if (uint32_t(now - enrollmentAt_) >= enrollmentMs_) {
        enrollment_ = false; return Scan::NeedsConfig;
      }
      capture_ = {}; memcpy(capture_.sourceBoxId, source_, sizeof(source_));
      memcpy(capture_.sessionId, session_, sizeof(session_)); capture_.uid = uid;
      captured_ = true; enrollment_ = false;
      return Scan::EnrollmentCaptured; // Does not install or approve a mapping.
    }
    for (size_t i = 0; i < config_.count; ++i) {
      if (config_.mappings[i].uid == uid) {
        selected_ = config_.mappings[i].destination; selectedAt_ = now;
        selectedValid_ = true; return Scan::Selected;
      }
    }
    return Scan::Unknown;
  }
  bool takeEnrollmentCapture(EnrollmentCapture &out) {
    if (!captured_) return false;
    out = capture_; captured_ = false; capture_ = {}; return true;
  }
  bool selection(uint32_t now, Destination &out) const {
    if (!selectedValid_ || !fresh(now) || uint32_t(now-selectedAt_) >= SelectionMs) return false;
    out = selected_; return true;
  }
  // Freeze route BEFORE recording; persist it with audio before queuing upload.
  bool beginMessage(uint32_t now, bool online, MessageRoute &out) {
    if (!online || busy_ || enrollment_) return false;
    Destination route;
    if (!selection(now, route)) return false;
    out = {}; memcpy(out.sourceBoxId, source_, sizeof(source_));
    out.configRevision = config_.revision; out.destination = route;
    busy_ = true; return true;
  }
  // queued=true only after durable audio+route commit. Send retries use that
  // snapshot; a later card/config must NEVER change the message's destination.
  void endMessage(bool queued) {
    if (!busy_) return;
    busy_ = false;
    if (queued) clearSelection();
  }
  void cancel() { if (!busy_) { clearSelection(); enrollment_ = false; captured_ = false; } }
 private:
  bool fresh(uint32_t now) const {
    return configured_ && uint32_t(now-refreshed_) < config_.leaseMs;
  }
  void clearSelection() { selectedValid_ = false; selected_ = {}; }
  char source_[37] = {};
  Config config_;
  uint32_t refreshed_ = 0, selectedAt_ = 0, enrollmentAt_ = 0, enrollmentMs_ = 0;
  bool configured_ = false, selectedValid_ = false, busy_ = false;
  bool enrollment_ = false, captured_ = false;
  Destination selected_;
  char session_[37] = {};
  EnrollmentCapture capture_;
};
}} // namespace pip::nfc
