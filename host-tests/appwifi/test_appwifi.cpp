// When an installed app's net_is_connected() may bring Wi-Fi up.

#include <cstdio>

#include "../../src/apps_local/runtime/AppWifiPolicy.h"

namespace {

int checks = 0;
int failures = 0;

void check(const bool ok, const char* what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::printf("  FAIL: %s\n", what);
  }
}

}  // namespace

int main() {
  using xapp::kWifiInputWindowMs;
  using xapp::kWifiRetryAfterMs;
  {
    xapp::WifiJoinPolicy p;
    p.noteInput(0);
    check(p.mayJoin(true, false, 0), "a tap joins, even at boot");
  }
  {
    xapp::WifiJoinPolicy p;
    p.noteInput(1000);
    check(p.mayJoin(true, false, 1000 + 1500), "deferred state-machine step joins within input window");
    check(!p.mayJoin(false, false, 1000), "init and render never join even right after input");
    check(!p.mayJoin(true, false, 1000 + kWifiInputWindowMs + 1), "stale idle pass does not join");
  }
  {
    const xapp::WifiJoinPolicy p;
    check(!p.mayJoin(true, false, 5000), "loop pass without noteInput does not join");
  }
  {
    xapp::WifiJoinPolicy p;
    p.noteInput(5000);
    check(!p.mayJoin(true, true, 5000), "a nearby match keeps the radio");
  }
  {
    xapp::WifiJoinPolicy p;
    p.noteInput(1000);
    p.joinFinished(false, 1000);
    check(!p.mayJoin(true, false, 1000 + kWifiRetryAfterMs), "joinFinished consumes armed input");
    p.noteInput(1000);
    check(!p.mayJoin(true, false, 1000), "no second join right after a failure");
    p.noteInput(1000 + kWifiRetryAfterMs - 1);
    check(!p.mayJoin(true, false, 1000 + kWifiRetryAfterMs - 1), "still waiting");
    p.noteInput(1000 + kWifiRetryAfterMs);
    check(p.mayJoin(true, false, 1000 + kWifiRetryAfterMs), "a later tap tries again");
    p.joinFinished(true, 40000);
    p.noteInput(40001);
    check(p.mayJoin(true, false, 40001), "a dropped connection can be rejoined at once");
  }
  {
    xapp::WifiJoinPolicy p;
    p.joinFinished(false, 0xFFFFFF00u);
    p.noteInput(0x10u);
    check(!p.mayJoin(true, false, 0x10u), "the wait holds across the millis() wrap");
    p.noteInput(0xFFFFFF00u + kWifiRetryAfterMs);
    check(p.mayJoin(true, false, 0xFFFFFF00u + kWifiRetryAfterMs), "and ends after it");
  }
  std::printf("%d checks, %d failed\n", checks, failures);
  return failures ? 1 : 0;
}
