#pragma once

#include <cerrno>
#include <cstdio>
#include <functional>
#include <string>

namespace clara {

struct SleepHal {
  bool usbConnected = false;
  bool wifiWasConnected = false;
  bool frontlightWasOn = false;
  bool hasStateExtended = false;

  std::function<void()> waitEpdcIdle;
  std::function<void()> setFrontlightOff;
  std::function<void()> teardownWifi;
  std::function<void()> syncFs;
  std::function<void(int)> sleepMs;
  std::function<void()> drainInputs;
  std::function<void(bool)> writeStateExtended;
  std::function<int()> writePowerStateMem;  // returns 0 on success, or positive errno
  std::function<void()> pollUntilWake;
  std::function<void()> reopenInputs;
  std::function<void()> restoreFrontlight;
  std::function<void()> restoreWifiAsync;
  std::function<void(const std::string&)> logMsg;
};

struct SleepResult {
  bool suspendedToRam = false;
  int memAttempts = 0;
  int lastErrno = 0;
  bool fellBackToPoll = false;
};

inline SleepResult executeKoboSleepSequence(const SleepHal& hal) {
  SleepResult res;
  auto log = [&](const std::string& msg) {
    if (hal.logMsg) hal.logMsg(msg);
  };
  auto sleepFor = [&](int ms) {
    if (hal.sleepMs && ms > 0) hal.sleepMs(ms);
  };

  {
    char buf[160];
    std::snprintf(buf, sizeof(buf),
                  "[SLEEP] Enter sleep: usb=%d wifi=%d ext=%d",
                  hal.usbConnected ? 1 : 0,
                  hal.wifiWasConnected ? 1 : 0,
                  hal.hasStateExtended ? 1 : 0);
    log(buf);
  }

  // 1. Wait for queued E-Ink EPDC refreshes (such as the Sleep Screen) to complete before suspend.
  if (hal.waitEpdcIdle) hal.waitEpdcIdle();

  // 2. Drop frontlight to 0 before powering down rails.
  if (hal.frontlightWasOn && hal.setFrontlightOff) {
    hal.setFrontlightOff();
  }

  // 3. Always tear down Wi-Fi & SDIO/Realtek/Marvell drivers cleanly before writing /sys/power/state,
  //    preventing kernel SDIO suspend hangs on Clara 2E (N506).
  if (hal.teardownWifi) hal.teardownWifi();

  // 4. Flush filesystems, allow EPDC PMIC auto-off settle window, and drain stale input events.
  if (hal.syncFs) hal.syncFs();
  sleepFor(600);
  if (hal.drainInputs) hal.drainInputs();

  // 5. Attempt kernel Suspend-to-RAM only when unplugged from USB.
  if (!hal.usbConnected) {
    if (hal.hasStateExtended && hal.writeStateExtended) {
      hal.writeStateExtended(true);
      if (hal.syncFs) hal.syncFs();
      sleepFor(200);
    }

    for (int attempt = 1; attempt <= 3; ++attempt) {
      res.memAttempts = attempt;
      int err = hal.writePowerStateMem ? hal.writePowerStateMem() : EPERM;
      if (err == 0) {
        res.suspendedToRam = true;
        res.lastErrno = 0;
        break;
      }
      res.lastErrno = err;
      if ((err == EBUSY || err == EAGAIN) && attempt < 3) {
        sleepFor(400);
      } else {
        break;
      }
    }

    // Invariant: ALWAYS restore /sys/power/state-extended back to 0 regardless of outcome.
    if (hal.hasStateExtended && hal.writeStateExtended) {
      hal.writeStateExtended(false);
    }
  }

  {
    char buf[160];
    std::snprintf(buf, sizeof(buf),
                  "[SLEEP] Suspend result: mem=%d attempts=%d errno=%d",
                  res.suspendedToRam ? 1 : 0, res.memAttempts, res.lastErrno);
    log(buf);
  }

  // 6. On USB power or kernel refusal, fall back safely to blocking power-key / cover poll().
  if (!res.suspendedToRam) {
    res.fellBackToPoll = true;
    if (hal.pollUntilWake) hal.pollUntilWake();
  }

  // 7. Post-wake hardware recovery: settle, reopen/drain evdev FDs, restore light & Wi-Fi.
  sleepFor(150);
  if (hal.reopenInputs) hal.reopenInputs();
  if (hal.drainInputs) hal.drainInputs();
  if (hal.frontlightWasOn && hal.restoreFrontlight) hal.restoreFrontlight();
  if (hal.wifiWasConnected && hal.restoreWifiAsync) hal.restoreWifiAsync();
  log("[SLEEP] Wake completed cleanly");
  return res;
}

}  // namespace clara
