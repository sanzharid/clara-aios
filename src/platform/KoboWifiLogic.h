#pragma once

#include <functional>
#include <string>

namespace clara {

struct WifiHal {
  std::string wifiModule;   // "moal" (Clara 2E), "8821cs", "dhd", etc.
  std::string iface;        // "mlan0", "wlan0", etc.
  std::string kmodDir;      // e.g. "/drivers/mx6sll-ntx/wifi"
  std::string countryCode;  // e.g. "NL", "US"
  std::string moalModPara;  // e.g. "nxp/wifi_mod_para_sd8987.conf"
  bool hasSdioWifiPwr = false;
  bool hasNtxIo = false;
  bool hasMlanKo = false;

  std::function<bool(bool on)> ntxWifiPower;
  std::function<bool(const std::string& path, const std::string& param1, const std::string& param2)> insmod;
  std::function<bool(const std::string& name)> rmmod;
  std::function<bool(const std::string& name)> isModuleLoaded;
  std::function<bool(const std::string& iface)> ifaceExists;
  std::function<bool(const std::string& iface, bool up)> bringIface;
  std::function<void(const std::string& iface)> stopUserspaceNet;
  std::function<void(const std::string& iface, const std::string& driver)> startUserspaceNet;
  std::function<void(int ms)> sleepMs;
  std::function<void(const std::string& msg)> logMsg;
};

inline bool executeKoboWifiEnable(const WifiHal& hal) {
  auto log = [&](const std::string& m) {
    if (hal.logMsg) hal.logMsg(m);
  };
  auto sleepFor = [&](int ms) {
    if (hal.sleepMs && ms > 0) hal.sleepMs(ms);
  };
  auto hasIface = [&]() {
    return hal.ifaceExists && hal.ifaceExists(hal.iface);
  };
  auto modLoaded = [&](const std::string& n) {
    return hal.isModuleLoaded && hal.isModuleLoaded(n);
  };

  log("[WIFI] Enable: mod=" + hal.wifiModule + " iface=" + hal.iface +
      " dir=" + hal.kmodDir + " cc=" + hal.countryCode);

  if (!hasIface()) {
    // 1. Power on Wi-Fi chip rail
    if ((hal.wifiModule == "moal" || !hal.hasSdioWifiPwr) && hal.hasNtxIo) {
      if (hal.ntxWifiPower) hal.ntxWifiPower(true);
    } else if (hal.hasSdioWifiPwr && !hal.kmodDir.empty() && !modLoaded("sdio_wifi_pwr")) {
      if (hal.insmod) hal.insmod(hal.kmodDir + "/sdio_wifi_pwr.ko", "", "");
    } else if (hal.hasNtxIo) {
      if (hal.ntxWifiPower) hal.ntxWifiPower(true);
    }
    sleepFor(250);

    // 2. Load kernel driver module(s) with exact chipset parameters
    if (!hal.kmodDir.empty() && hal.insmod) {
      if (hal.wifiModule == "moal") {
        if (hal.hasMlanKo && !modLoaded("mlan")) {
          hal.insmod(hal.kmodDir + "/mlan.ko", "", "");
          sleepFor(250);
        }
        if (!modLoaded("moal")) {
          std::string p1 = hal.moalModPara.empty() ? "" : ("mod_para=" + hal.moalModPara);
          std::string p2 = hal.countryCode.empty() ? "" : ("reg_alpha2=" + hal.countryCode);
          hal.insmod(hal.kmodDir + "/moal.ko", p1, p2);
        }
      } else if (!hal.wifiModule.empty() && !modLoaded(hal.wifiModule)) {
        std::string p1;
        if (hal.wifiModule == "8821cs" && !hal.countryCode.empty()) {
          p1 = "rtw_country_code=" + hal.countryCode;
        }
        hal.insmod(hal.kmodDir + "/" + hal.wifiModule + ".ko", p1, "");
      }
    }

    // 3. Wait up to 2s for SDIO probe to register the network interface
    for (int i = 0; i < 10 && !hasIface(); ++i) {
      sleepFor(200);
    }
  }

  if (hal.bringIface) {
    hal.bringIface(hal.iface, true);
  }
  sleepFor(100);

  if (hal.startUserspaceNet) {
    std::string drv = (hal.wifiModule == "moal" || hal.wifiModule == "8821cs") ? "nl80211" : "nl80211,wext";
    hal.startUserspaceNet(hal.iface, drv);
  }

  bool ok = hasIface();
  log(std::string("[WIFI] Enable result: iface=") + (ok ? "PRESENT" : "MISSING"));
  return ok;
}

inline void executeKoboWifiDisable(const WifiHal& hal, bool unloadModules) {
  auto log = [&](const std::string& m) {
    if (hal.logMsg) hal.logMsg(m);
  };
  auto sleepFor = [&](int ms) {
    if (hal.sleepMs && ms > 0) hal.sleepMs(ms);
  };
  auto modLoaded = [&](const std::string& n) {
    return hal.isModuleLoaded && hal.isModuleLoaded(n);
  };
  auto tryRm = [&](const std::string& n) {
    if (!n.empty() && modLoaded(n) && hal.rmmod) {
      hal.rmmod(n);
    }
  };

  log(std::string("[WIFI] Disable: mod=") + hal.wifiModule + " iface=" + hal.iface +
      " unload=" + (unloadModules ? "1" : "0"));

  if (hal.stopUserspaceNet) {
    hal.stopUserspaceNet(hal.iface);
  }
  if (hal.ifaceExists && hal.ifaceExists(hal.iface)) {
    if (hal.bringIface) hal.bringIface(hal.iface, false);
    sleepFor(200);
  }

  if (unloadModules) {
    if (!hal.wifiModule.empty() && hal.wifiModule != "mlan" && hal.wifiModule != "dhd" &&
        hal.wifiModule != "sdio_wifi_pwr") {
      tryRm(hal.wifiModule);
    }
    tryRm("8821cs");
    tryRm("moal");
    sleepFor(200);
    tryRm("mlan");
    tryRm("dhd");

    if (modLoaded("sdio_wifi_pwr")) {
      if (hal.rmmod) hal.rmmod("sdio_wifi_pwr");
    } else if (hal.hasNtxIo && hal.wifiModule == "moal") {
      if (hal.ntxWifiPower) hal.ntxWifiPower(false);
    }
    sleepFor(200);
  }
}

}  // namespace clara
