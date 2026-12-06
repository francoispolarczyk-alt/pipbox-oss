#include "../../firmware/voice_box_telegram_v1/PipPoll.h"
#include <cassert>
#include <cstdio>
#include <stdint.h>

int main() {
  using pip::kActivePollMs;
  using pip::kActiveWindowMs;
  using pip::kQuietPollMs;

  assert(kQuietPollMs == 60000);
  assert(kActivePollMs == 15000);
  assert(kActiveWindowMs == 180000);

  assert(pip::pollDue(0, 0, 0));
  assert(!pip::inActiveWindow(1000, 0));
  assert(!pip::pollDue(1000, 1, 0));
  assert(!pip::pollDue(kQuietPollMs, 1, 0));
  assert(pip::pollDue(1 + kQuietPollMs, 1, 0));

  const uint32_t activity = 100000;
  assert(pip::inActiveWindow(activity + kActiveWindowMs - 1, activity));
  assert(!pip::inActiveWindow(activity + kActiveWindowMs, activity));
  assert(!pip::pollDue(activity + kActivePollMs - 1, activity, activity));
  assert(pip::pollDue(activity + kActivePollMs, activity, activity));
  assert(pip::pollDue(activity + kActiveWindowMs, activity, activity));

  const uint32_t last = 1000;
  const uint32_t now = last + 20000;
  assert(!pip::pollDue(now, last, 0));
  assert(pip::pollDue(now, last, now - 1000));

  const uint32_t late = 0xFFFFF000u;
  assert(!pip::pollDue(late + 1000, late, 0));
  assert(pip::pollDue(late + kQuietPollMs, late, 0));

  std::puts("PASS quiet 60s poll, 15s for 3 minutes after activity");
  return 0;
}
