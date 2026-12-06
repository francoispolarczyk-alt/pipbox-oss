#pragma once
#include <stdint.h>

// Quiet Telegram boxes poll the Worker on one timer. Readiness rides on that
// same inbox response, so /v1/health is not a second request.
// Host-testable; millis() values are uint32_t (they wrap).
namespace pip {

constexpr uint32_t kQuietPollMs = 60000;
constexpr uint32_t kActivePollMs = 15000;
constexpr uint32_t kActiveWindowMs = 180000;

// activityAtMs == 0 means the box has not sent or received yet.
inline bool inActiveWindow(uint32_t nowMs, uint32_t activityAtMs) {
  return activityAtMs != 0 && (nowMs - activityAtMs) < kActiveWindowMs;
}

inline uint32_t pollIntervalMs(uint32_t nowMs, uint32_t activityAtMs) {
  return inActiveWindow(nowMs, activityAtMs) ? kActivePollMs : kQuietPollMs;
}

// lastPollMs == 0 forces an immediate poll (boot and the POLL1 serial command).
inline bool pollDue(uint32_t nowMs, uint32_t lastPollMs, uint32_t activityAtMs) {
  if (lastPollMs == 0) return true;
  return (nowMs - lastPollMs) >= pollIntervalMs(nowMs, activityAtMs);
}

}
