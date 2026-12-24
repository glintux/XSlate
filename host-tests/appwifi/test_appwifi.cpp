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
  using xapp::kWifiRetryAfterMs;
  {
    const xapp::WifiJoinPolicy p;
    check(p.mayJoin(true, false, 0), "a tap joins, even at boot");
    check(!p.mayJoin(false, false, 5000), "init, render and idle passes do not");
    check(!p.mayJoin(true, true, 5000), "a nearby match keeps the radio");
  }
  {
    xapp::WifiJoinPolicy p;
    p.joinFinished(false, 1000);
    check(!p.mayJoin(true, false, 1000), "no second join right after a failure");
    check(!p.mayJoin(true, false, 1000 + kWifiRetryAfterMs - 1), "still waiting");
    check(p.mayJoin(true, false, 1000 + kWifiRetryAfterMs), "a later tap tries again");
    p.joinFinished(true, 40000);
    check(p.mayJoin(true, false, 40001), "a dropped connection can be rejoined at once");
  }
  {
    xapp::WifiJoinPolicy p;
    p.joinFinished(false, 0xFFFFFF00u);
    check(!p.mayJoin(true, false, 0x10u), "the wait holds across the millis() wrap");
    check(p.mayJoin(true, false, 0xFFFFFF00u + kWifiRetryAfterMs), "and ends after it");
  }
  std::printf("%d checks, %d failed\n", checks, failures);
  return failures ? 1 : 0;
}
