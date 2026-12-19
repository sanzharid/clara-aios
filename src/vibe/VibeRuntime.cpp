#include "vibe/VibeRuntime.h"

#include <ArduinoJson.h>

extern "C" {
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
}

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace clara {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kWatchdogStep = 50000;
constexpr int kWatchdogMaxTicks = 12;  // 600k VM instructions per callback
constexpr const char* kCtxRegistryKey = "__clara_vibe_ctx";

VibeRuntime::VmContext* getCtx(lua_State* L) {
  lua_getfield(L, LUA_REGISTRYINDEX, kCtxRegistryKey);
  auto* ctx = static_cast<VibeRuntime::VmContext*>(lua_touserdata(L, -1));
  lua_pop(L, 1);
  return ctx;
}

void watchdogHook(lua_State* L, lua_Debug* /*ar*/) {
  auto* ctx = getCtx(L);
  if (!ctx) return;
  ctx->hookTicks++;
  if (ctx->hookTicks > kWatchdogMaxTicks) {
    luaL_error(L, "Script execution limit exceeded");
  }
}

bool readFileAll(const fs::path& p, std::string& out) {
  std::ifstream ifs(p, std::ios::binary);
  if (!ifs) return false;
  std::ostringstream oss;
  oss << ifs.rdbuf();
  out = oss.str();
  return true;
}

bool writeFileAll(const fs::path& p, const std::string& data) {
  std::error_code ec;
  fs::create_directories(p.parent_path(), ec);
  fs::path tmp = p;
  tmp += ".tmp";
  {
    std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
    ofs.flush();
    if (!ofs) return false;
  }
  fs::remove(p, ec);
  ec.clear();
  fs::rename(tmp, p, ec);
  if (ec) {
    fs::remove(tmp, ec);
    return false;
  }
  return true;
}

std::string urlEncodeStr(const std::string& s) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(s.size() * 2);
  for (unsigned char c : s) {
    if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      out.push_back(static_cast<char>(c));
    } else if (c == ' ') {
      out += "%20";
    } else {
      out.push_back('%');
      out.push_back(kHex[(c >> 4) & 0xF]);
      out.push_back(kHex[c & 0xF]);
    }
  }
  return out;
}

FontStyle parseFontStyle(const char* name) {
  if (!name) return FontStyle::SansRegular;
  std::string s(name);
  if (s == "bold") return FontStyle::SansBold;
  if (s == "italic") return FontStyle::SansItalic;
  if (s == "serif") return FontStyle::SerifRegular;
  if (s == "serif_bold") return FontStyle::SerifBold;
  if (s == "serif_italic") return FontStyle::SerifItalic;
  return FontStyle::SansRegular;
}

TextAlign parseTextAlign(const char* name) {
  if (!name) return TextAlign::Left;
  std::string s(name);
  if (s == "center") return TextAlign::Center;
  if (s == "right") return TextAlign::Right;
  return TextAlign::Left;
}

uint8_t clampGray(lua_Number v) {
  int i = static_cast<int>(std::lround(v));
  return static_cast<uint8_t>(std::clamp(i, 0, 255));
}

bool isFieldSecret(const VibeAppManifest& m, const std::string& key) {
  for (const auto& f : m.fields) {
    if (f.key == key) return f.type == "secret";
  }
  return false;
}

std::string fieldDefault(const VibeAppManifest& m, const std::string& key) {
  for (const auto& f : m.fields) {
    if (f.key == key) return f.defaultVal;
  }
  return {};
}

// --- JSON <-> Lua conversion ---
void pushJsonVariant(lua_State* L, JsonVariantConst v) {
  if (v.isNull()) {
    lua_pushnil(L);
  } else if (v.is<bool>()) {
    lua_pushboolean(L, v.as<bool>() ? 1 : 0);
  } else if (v.is<int64_t>()) {
    lua_pushinteger(L, static_cast<lua_Integer>(v.as<int64_t>()));
  } else if (v.is<double>()) {
    lua_pushnumber(L, static_cast<lua_Number>(v.as<double>()));
  } else if (v.is<const char*>()) {
    const char* s = v.as<const char*>();
    lua_pushstring(L, s ? s : "");
  } else if (v.is<JsonArrayConst>()) {
    JsonArrayConst arr = v.as<JsonArrayConst>();
    lua_createtable(L, static_cast<int>(arr.size()), 0);
    lua_Integer idx = 1;
    for (JsonVariantConst el : arr) {
      pushJsonVariant(L, el);
      lua_rawseti(L, -2, idx++);
    }
  } else if (v.is<JsonObjectConst>()) {
    JsonObjectConst obj = v.as<JsonObjectConst>();
    lua_createtable(L, 0, static_cast<int>(obj.size()));
    for (JsonPairConst kv : obj) {
      lua_pushstring(L, kv.key().c_str());
      pushJsonVariant(L, kv.value());
      lua_rawset(L, -3);
    }
  } else {
    lua_pushnil(L);
  }
}

void writeLuaToJson(lua_State* L, int idx, JsonVariant dst, int depth = 0) {
  if (depth > 10) {
    dst.set(nullptr);
    return;
  }
  int absIdx = lua_absindex(L, idx);
  int t = lua_type(L, absIdx);
  if (t == LUA_TBOOLEAN) {
    dst.set(lua_toboolean(L, absIdx) != 0);
  } else if (t == LUA_TNUMBER) {
    if (lua_isinteger(L, absIdx)) dst.set(static_cast<int64_t>(lua_tointeger(L, absIdx)));
    else dst.set(static_cast<double>(lua_tonumber(L, absIdx)));
  } else if (t == LUA_TSTRING) {
    dst.set(std::string(lua_tostring(L, absIdx)));
  } else if (t == LUA_TTABLE) {
    // Check if sequential 1-based array
    lua_Integer maxInt = 0;
    size_t count = 0;
    bool isArr = true;
    lua_pushnil(L);
    while (lua_next(L, absIdx) != 0) {
      ++count;
      if (lua_type(L, -2) == LUA_TNUMBER && lua_isinteger(L, -2)) {
        lua_Integer k = lua_tointeger(L, -2);
        if (k < 1) isArr = false;
        else if (k > maxInt) maxInt = k;
      } else {
        isArr = false;
      }
      lua_pop(L, 1);
    }
    if (isArr && count > 0 && static_cast<size_t>(maxInt) == count) {
      JsonArray arr = dst.to<JsonArray>();
      for (lua_Integer i = 1; i <= maxInt; ++i) {
        lua_rawgeti(L, absIdx, i);
        JsonVariant slot = arr.add<JsonVariant>();
        writeLuaToJson(L, -1, slot, depth + 1);
        lua_pop(L, 1);
      }
    } else {
      JsonObject obj = dst.to<JsonObject>();
      lua_pushnil(L);
      while (lua_next(L, absIdx) != 0) {
        if (lua_type(L, -2) == LUA_TSTRING) {
          const char* key = lua_tostring(L, -2);
          JsonVariant slot = obj[key].to<JsonVariant>();
          writeLuaToJson(L, -1, slot, depth + 1);
        }
        lua_pop(L, 1);
      }
    }
  } else {
    dst.set(nullptr);
  }
}

// --- Vector helpers for aviation radar & icons ---
void fillTriangle(Canvas& c, float x0, float y0, float x1, float y1, float x2, float y2, uint8_t col) {
  int minX = std::max(0, static_cast<int>(std::floor(std::min({x0, x1, x2}))));
  int maxX = std::min(Canvas::WIDTH - 1, static_cast<int>(std::ceil(std::max({x0, x1, x2}))));
  int minY = std::max(0, static_cast<int>(std::floor(std::min({y0, y1, y2}))));
  int maxY = std::min(Canvas::HEIGHT - 1, static_cast<int>(std::ceil(std::max({y0, y1, y2}))));
  auto edge = [](float ax, float ay, float bx, float by, float px, float py) {
    return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
  };
  float area = edge(x0, y0, x1, y1, x2, y2);
  if (std::fabs(area) < 0.001f) return;
  float sign = (area > 0) ? 1.0f : -1.0f;
  for (int y = minY; y <= maxY; ++y) {
    float py = y + 0.5f;
    for (int x = minX; x <= maxX; ++x) {
      float px = x + 0.5f;
      if (edge(x0, y0, x1, y1, px, py) * sign >= 0 &&
          edge(x1, y1, x2, y2, px, py) * sign >= 0 &&
          edge(x2, y2, x0, y0, px, py) * sign >= 0) {
        c.setPixel(x, y, col);
      }
    }
  }
}

void drawDashedCircle(Canvas& c, int cx, int cy, int r, uint8_t col, int segments = 48) {
  if (r <= 2 || segments < 4) return;
  double step = (2.0 * kPi) / segments;
  for (int i = 0; i < segments; i += 2) {
    double a0 = i * step;
    double a1 = (i + 0.95) * step;
    int x0 = cx + static_cast<int>(std::lround(std::cos(a0) * r));
    int y0 = cy + static_cast<int>(std::lround(std::sin(a0) * r));
    int x1 = cx + static_cast<int>(std::lround(std::cos(a1) * r));
    int y1 = cy + static_cast<int>(std::lround(std::sin(a1) * r));
    c.drawLine(x0, y0, x1, y1, col, 2);
  }
}

void drawAircraftVector(Canvas& c, int cx, int cy, int size, double headingDeg, bool filled, bool selected) {
  double rad = headingDeg * kPi / 180.0;
  double sn = std::sin(rad);
  double cs = std::cos(rad);
  // Local coordinates where +y is forward (North = -screenY)
  auto rot = [&](float lx, float ly) -> std::pair<float, float> {
    float wx = static_cast<float>(cx) + static_cast<float>(lx * cs + ly * sn) * size;
    float wy = static_cast<float>(cy) + static_cast<float>(lx * sn - ly * cs) * size;
    return {wx, wy};
  };

  if (selected) {
    c.drawCircle(cx, cy, static_cast<int>(size * 0.98f), color::BLACK, 3);
    c.fillCircle(cx, cy, static_cast<int>(size * 0.80f), color::WHITE);
  }

  uint8_t col = filled ? color::BLACK : color::INK_BODY;
  // Fuselage nose-to-tail
  auto nose = rot(0.0f, 0.58f);
  auto tail = rot(0.0f, -0.52f);
  // Main swept wings
  auto wlTip = rot(-0.56f, -0.10f);
  auto wlRootF = rot(-0.08f, 0.18f);
  auto wlRootB = rot(-0.08f, -0.06f);
  auto wrTip = rot(0.56f, -0.10f);
  auto wrRootF = rot(0.08f, 0.18f);
  auto wrRootB = rot(0.08f, -0.06f);
  // Tailplane
  auto tlTip = rot(-0.26f, -0.46f);
  auto trTip = rot(0.26f, -0.46f);
  auto tMidF = rot(0.0f, -0.28f);
  auto tMidB = rot(0.0f, -0.48f);

  if (filled) {
    c.drawLine(static_cast<int>(nose.first), static_cast<int>(nose.second),
               static_cast<int>(tail.first), static_cast<int>(tail.second), col, std::max(3, size / 7));
    fillTriangle(c, wlRootF.first, wlRootF.second, wlTip.first, wlTip.second, wlRootB.first, wlRootB.second, col);
    fillTriangle(c, wrRootF.first, wrRootF.second, wrTip.first, wrTip.second, wrRootB.first, wrRootB.second, col);
    fillTriangle(c, tMidF.first, tMidF.second, tlTip.first, tlTip.second, tMidB.first, tMidB.second, col);
    fillTriangle(c, tMidF.first, tMidF.second, trTip.first, trTip.second, tMidB.first, tMidB.second, col);
  } else {
    c.drawLine(static_cast<int>(nose.first), static_cast<int>(nose.second),
               static_cast<int>(tail.first), static_cast<int>(tail.second), col, 3);
    c.drawLine(static_cast<int>(wlRootF.first), static_cast<int>(wlRootF.second),
               static_cast<int>(wlTip.first), static_cast<int>(wlTip.second), col, 3);
    c.drawLine(static_cast<int>(wrRootF.first), static_cast<int>(wrRootF.second),
               static_cast<int>(wrTip.first), static_cast<int>(wrTip.second), col, 3);
    c.drawLine(static_cast<int>(tlTip.first), static_cast<int>(tlTip.second),
               static_cast<int>(trTip.first), static_cast<int>(trTip.second), col, 2);
  }
}

void computeHaversine(double lat1, double lon1, double lat2, double lon2,
                      double& distKmOut, double& bearingDegOut) {
  constexpr double kR = 6371.0;
  double rLat1 = lat1 * kPi / 180.0;
  double rLat2 = lat2 * kPi / 180.0;
  double dLat = (lat2 - lat1) * kPi / 180.0;
  double dLon = (lon2 - lon1) * kPi / 180.0;
  double a = std::sin(dLat / 2) * std::sin(dLat / 2) +
             std::cos(rLat1) * std::cos(rLat2) * std::sin(dLon / 2) * std::sin(dLon / 2);
  double c = 2.0 * std::atan2(std::sqrt(a), std::sqrt(std::max(0.0, 1.0 - a)));
  distKmOut = kR * c;
  double y = std::sin(dLon) * std::cos(rLat2);
  double x = std::cos(rLat1) * std::sin(rLat2) - std::sin(rLat1) * std::cos(rLat2) * std::cos(dLon);
  double brng = std::atan2(y, x) * 180.0 / kPi;
  bearingDegOut = std::fmod(brng + 360.0, 360.0);
}

// ============================================================================
// Lua bindings: clara.*
// ============================================================================

int l_config_get(lua_State* L) {
  auto* ctx = getCtx(L);
  const char* key = luaL_checkstring(L, 1);
  const char* def = luaL_optstring(L, 2, "");
  if (!ctx) {
    lua_pushstring(L, def);
    return 1;
  }
  auto sit = ctx->secrets.find(key);
  if (sit != ctx->secrets.end() && !sit->second.empty()) {
    lua_pushstring(L, sit->second.c_str());
    return 1;
  }
  auto cit = ctx->config.find(key);
  if (cit != ctx->config.end() && !cit->second.empty()) {
    lua_pushstring(L, cit->second.c_str());
    return 1;
  }
  std::string mdef = fieldDefault(ctx->manifest, key);
  if (!mdef.empty()) {
    lua_pushstring(L, mdef.c_str());
    return 1;
  }
  lua_pushstring(L, def);
  return 1;
}

int l_config_set(lua_State* L) {
  auto* ctx = getCtx(L);
  const char* key = luaL_checkstring(L, 1);
  const char* val = luaL_optstring(L, 2, "");
  if (!ctx) return 0;
  if (isFieldSecret(ctx->manifest, key)) {
    ctx->secrets[key] = val;
    if (!ctx->dryRun && !ctx->dataDir.empty() && !ctx->appId.empty()) {
      VibeRuntime::saveSecrets(ctx->dataDir, ctx->appId, ctx->secrets);
    }
  } else {
    ctx->config[key] = val;
    if (!ctx->dryRun && !ctx->dataDir.empty() && !ctx->appId.empty()) {
      VibeRuntime::saveConfig(ctx->dataDir, ctx->appId, ctx->config);
    }
  }
  return 0;
}

int l_http_get(lua_State* L) {
  auto* ctx = getCtx(L);
  const char* url = luaL_checkstring(L, 1);
  int timeoutSec = static_cast<int>(luaL_optinteger(L, 2, 20));
  timeoutSec = std::clamp(timeoutSec, 5, 60);
  if (!ctx || ctx->dryRun || !ctx->platform) {
    lua_pushboolean(L, 0);
    lua_pushinteger(L, 0);
    lua_pushstring(L, "dry-run");
    return 3;
  }
  int status = 0;
  std::string body;
  bool ok = ctx->platform->httpGet(url, status, body, timeoutSec);
  lua_pushboolean(L, ok ? 1 : 0);
  lua_pushinteger(L, status);
  lua_pushlstring(L, body.data(), body.size());
  return 3;
}

int l_http_post_json(lua_State* L) {
  auto* ctx = getCtx(L);
  const char* url = luaL_checkstring(L, 1);
  size_t bodyLen = 0;
  const char* bodyStr = luaL_checklstring(L, 2, &bodyLen);
  std::vector<std::pair<std::string, std::string>> headers = {{"Content-Type", "application/json"}};
  if (lua_istable(L, 3)) {
    lua_pushnil(L);
    while (lua_next(L, 3) != 0) {
      if (lua_type(L, -2) == LUA_TSTRING && lua_type(L, -1) == LUA_TSTRING) {
        std::string k = lua_tostring(L, -2);
        std::string v = lua_tostring(L, -1);
        if (k == "Content-Type" || k == "content-type") headers[0] = {k, v};
        else headers.emplace_back(k, v);
      }
      lua_pop(L, 1);
    }
  }
  int timeoutSec = static_cast<int>(luaL_optinteger(L, 4, 25));
  timeoutSec = std::clamp(timeoutSec, 5, 60);
  if (!ctx || ctx->dryRun || !ctx->platform) {
    lua_pushboolean(L, 0);
    lua_pushinteger(L, 0);
    lua_pushstring(L, "dry-run");
    return 3;
  }
  int status = 0;
  std::string resp;
  bool ok = ctx->platform->httpPostJson(url, headers, std::string(bodyStr, bodyLen), status, resp, timeoutSec);
  lua_pushboolean(L, ok ? 1 : 0);
  lua_pushinteger(L, status);
  lua_pushlstring(L, resp.data(), resp.size());
  return 3;
}

int l_json_decode(lua_State* L) {
  size_t len = 0;
  const char* raw = luaL_checklstring(L, 1, &len);
  JsonDocument doc;
  if (deserializeJson(doc, raw, len) != DeserializationError::Ok) {
    lua_pushnil(L);
    lua_pushstring(L, "Invalid JSON");
    return 2;
  }
  pushJsonVariant(L, doc.as<JsonVariantConst>());
  return 1;
}

int l_json_encode(lua_State* L) {
  JsonDocument doc;
  JsonVariant root = doc.to<JsonVariant>();
  writeLuaToJson(L, 1, root);
  std::string out;
  serializeJson(doc, out);
  lua_pushlstring(L, out.data(), out.size());
  return 1;
}

int l_url_encode(lua_State* L) {
  const char* s = luaL_checkstring(L, 1);
  std::string enc = urlEncodeStr(s);
  lua_pushlstring(L, enc.data(), enc.size());
  return 1;
}

int l_geocode(lua_State* L) {
  auto* ctx = getCtx(L);
  std::string addr = luaL_checkstring(L, 1);
  if (!ctx || addr.empty()) {
    lua_pushboolean(L, 0);
    return 1;
  }
  // Check cache first
  if (ctx->config["_geo_addr"] == addr && !ctx->config["_geo_lat"].empty() && !ctx->config["_geo_lon"].empty()) {
    lua_pushboolean(L, 1);
    lua_pushnumber(L, std::atof(ctx->config["_geo_lat"].c_str()));
    lua_pushnumber(L, std::atof(ctx->config["_geo_lon"].c_str()));
    lua_pushstring(L, ctx->config["_geo_label"].c_str());
    return 4;
  }
  if (ctx->dryRun || !ctx->platform) {
    lua_pushboolean(L, 0);
    return 1;
  }

  auto saveGeo = [&](double lat, double lon, const std::string& label) {
    char bLat[32], bLon[32];
    std::snprintf(bLat, sizeof(bLat), "%.6f", lat);
    std::snprintf(bLon, sizeof(bLon), "%.6f", lon);
    ctx->config["_geo_addr"] = addr;
    ctx->config["_geo_lat"] = bLat;
    ctx->config["_geo_lon"] = bLon;
    ctx->config["_geo_label"] = label;
    if (!ctx->dataDir.empty() && !ctx->appId.empty()) {
      VibeRuntime::saveConfig(ctx->dataDir, ctx->appId, ctx->config);
    }
    lua_pushboolean(L, 1);
    lua_pushnumber(L, lat);
    lua_pushnumber(L, lon);
    lua_pushstring(L, label.c_str());
  };

  // 1. OpenStreetMap Nominatim (works for full street addresses & cities, keyless)
  {
    int st = 0;
    std::string body;
    std::string url = "https://nominatim.openstreetmap.org/search?format=json&limit=1&q=" + urlEncodeStr(addr);
    if (ctx->platform->httpGet(url, st, body, 15) && st >= 200 && st < 300) {
      JsonDocument doc;
      if (deserializeJson(doc, body) == DeserializationError::Ok && doc.is<JsonArrayConst>() && doc.size() > 0) {
        JsonObjectConst first = doc[0].as<JsonObjectConst>();
        const char* latS = first["lat"] | "";
        const char* lonS = first["lon"] | "";
        if (latS[0] && lonS[0]) {
          std::string label = first["name"] | (first["display_name"] | addr.c_str());
          if (label.size() > 36) label = label.substr(0, 33) + "...";
          saveGeo(std::atof(latS), std::atof(lonS), label);
          return 4;
        }
      }
    }
  }
  // 2. Fallback: Open-Meteo Geocoding API (keyless, fast for cities/towns)
  {
    int st = 0;
    std::string body;
    std::string url = "https://geocoding-api.open-meteo.com/v1/search?count=1&format=json&name=" + urlEncodeStr(addr);
    if (ctx->platform->httpGet(url, st, body, 12) && st >= 200 && st < 300) {
      JsonDocument doc;
      if (deserializeJson(doc, body) == DeserializationError::Ok && doc["results"].is<JsonArrayConst>() && doc["results"].size() > 0) {
        JsonObjectConst first = doc["results"][0].as<JsonObjectConst>();
        double lat = first["latitude"] | 0.0;
        double lon = first["longitude"] | 0.0;
        std::string label = first["name"] | addr;
        const char* cc = first["country_code"] | "";
        if (cc[0]) label += std::string(", ") + cc;
        saveGeo(lat, lon, label);
        return 4;
      }
    }
  }

  lua_pushboolean(L, 0);
  return 1;
}

int l_haversine_km(lua_State* L) {
  double lat1 = luaL_checknumber(L, 1);
  double lon1 = luaL_checknumber(L, 2);
  double lat2 = luaL_checknumber(L, 3);
  double lon2 = luaL_checknumber(L, 4);
  double dist = 0.0, brng = 0.0;
  computeHaversine(lat1, lon1, lat2, lon2, dist, brng);
  lua_pushnumber(L, dist);
  lua_pushnumber(L, brng);
  return 2;
}

int l_now(lua_State* L) {
  lua_pushinteger(L, static_cast<lua_Integer>(std::time(nullptr)));
  return 1;
}

int l_time_str(lua_State* L) {
  std::time_t t = std::time(nullptr);
  struct tm lt {};
#if defined(_WIN32)
  localtime_s(&lt, &t);
#else
  localtime_r(&t, &lt);
#endif
  char buf[16];
  std::snprintf(buf, sizeof(buf), "%02d:%02d", lt.tm_hour, lt.tm_min);
  lua_pushstring(L, buf);
  return 1;
}

int l_log(lua_State* L) {
  auto* ctx = getCtx(L);
  const char* msg = luaL_optstring(L, 1, "");
  if (ctx && ctx->platform) {
    ctx->platform->log("[VIBE:" + ctx->appId + "] " + msg);
  }
  return 0;
}

int l_toast(lua_State* L) {
  auto* ctx = getCtx(L);
  if (ctx) ctx->pendingToast = luaL_optstring(L, 1, "");
  return 0;
}

int l_request_fetch(lua_State* L) {
  auto* ctx = getCtx(L);
  if (ctx) ctx->needsFetch = true;
  return 0;
}

int l_request_setup(lua_State* L) {
  auto* ctx = getCtx(L);
  if (ctx) ctx->needsSetup = true;
  return 0;
}

// --- Graphics / UI SDK ---
int l_clear(lua_State* L) {
  auto* ctx = getCtx(L);
  if (!ctx || !ctx->canvas) return 0;
  uint8_t col = clampGray(luaL_optnumber(L, 1, color::WHITE));
  ctx->canvas->fillRect(0, 84, Canvas::WIDTH, 1228, col);
  return 0;
}

int l_text(lua_State* L) {
  auto* ctx = getCtx(L);
  if (!ctx || !ctx->canvas || !ctx->fonts) return 0;
  int x = static_cast<int>(luaL_checknumber(L, 1));
  int y = static_cast<int>(luaL_checknumber(L, 2));
  const char* str = luaL_optstring(L, 3, "");
  int size = std::clamp(static_cast<int>(luaL_optinteger(L, 4, 24)), 12, 120);
  FontStyle style = parseFontStyle(luaL_optstring(L, 5, "regular"));
  uint8_t col = clampGray(luaL_optnumber(L, 6, color::BLACK));
  TextAlign align = parseTextAlign(luaL_optstring(L, 7, "left"));
  int maxW = static_cast<int>(luaL_optinteger(L, 8, 0));
  ctx->fonts->drawText(*ctx->canvas, x, y, str, {style, size, col, align, maxW});
  return 0;
}

int l_wrap_text(lua_State* L) {
  auto* ctx = getCtx(L);
  if (!ctx || !ctx->canvas || !ctx->fonts) return 0;
  int x = static_cast<int>(luaL_checknumber(L, 1));
  int y = static_cast<int>(luaL_checknumber(L, 2));
  int w = static_cast<int>(luaL_checknumber(L, 3));
  int h = static_cast<int>(luaL_checknumber(L, 4));
  const char* str = luaL_optstring(L, 5, "");
  int size = std::clamp(static_cast<int>(luaL_optinteger(L, 6, 24)), 12, 96);
  FontStyle style = parseFontStyle(luaL_optstring(L, 7, "regular"));
  uint8_t col = clampGray(luaL_optnumber(L, 8, color::INK_BODY));
  TextAlign align = parseTextAlign(luaL_optstring(L, 9, "left"));
  int lineGap = static_cast<int>(luaL_optinteger(L, 10, 8));
  auto res = ctx->fonts->drawWrappedText(*ctx->canvas, x, y, w, h, str, {style, size, col, align, 0, lineGap});
  lua_pushinteger(L, res.endY);
  return 1;
}

int l_measure_text(lua_State* L) {
  auto* ctx = getCtx(L);
  if (!ctx || !ctx->fonts) {
    lua_pushinteger(L, 0);
    return 1;
  }
  const char* str = luaL_optstring(L, 1, "");
  int size = std::clamp(static_cast<int>(luaL_optinteger(L, 2, 24)), 12, 120);
  FontStyle style = parseFontStyle(luaL_optstring(L, 3, "regular"));
  lua_pushinteger(L, ctx->fonts->measureText(str, style, size));
  return 1;
}

int l_card(lua_State* L) {
  auto* ctx = getCtx(L);
  if (!ctx || !ctx->canvas) return 0;
  int x = static_cast<int>(luaL_checknumber(L, 1));
  int y = static_cast<int>(luaL_checknumber(L, 2));
  int w = static_cast<int>(luaL_checknumber(L, 3));
  int h = static_cast<int>(luaL_checknumber(L, 4));
  uint8_t fill = color::WHITE;
  uint8_t border = color::BLACK;
  int borderW = 2;
  int radius = 18;
  bool shadow = false;
  std::string hitId;
  if (lua_istable(L, 5)) {
    lua_getfield(L, 5, "fill"); if (lua_isnumber(L, -1)) fill = clampGray(lua_tonumber(L, -1)); lua_pop(L, 1);
    lua_getfield(L, 5, "border"); if (lua_isnumber(L, -1)) border = clampGray(lua_tonumber(L, -1)); lua_pop(L, 1);
    lua_getfield(L, 5, "borderW"); if (lua_isnumber(L, -1)) borderW = std::clamp(static_cast<int>(lua_tointeger(L, -1)), 0, 8); lua_pop(L, 1);
    lua_getfield(L, 5, "radius"); if (lua_isnumber(L, -1)) radius = std::clamp(static_cast<int>(lua_tointeger(L, -1)), 0, 48); lua_pop(L, 1);
    lua_getfield(L, 5, "shadow"); if (lua_isboolean(L, -1)) shadow = lua_toboolean(L, -1) != 0; lua_pop(L, 1);
    lua_getfield(L, 5, "hitId"); if (lua_isstring(L, -1)) hitId = lua_tostring(L, -1); lua_pop(L, 1);
  }
  if (shadow) ctx->canvas->fillRoundedRect(x + 4, y + 5, w, h, radius, color::BORDER_LIGHT);
  ctx->canvas->fillRoundedRect(x, y, w, h, radius, fill);
  if (borderW > 0) ctx->canvas->drawRoundedRect(x, y, w, h, radius, border, borderW);
  if (!hitId.empty() && ctx->hits) ctx->hits->add(hitId, {x, y, w, h});
  return 0;
}

int l_button(lua_State* L) {
  auto* ctx = getCtx(L);
  if (!ctx || !ctx->canvas || !ctx->fonts || !ctx->hits) return 0;
  std::string id = luaL_checkstring(L, 1);
  int x = static_cast<int>(luaL_checknumber(L, 2));
  int y = static_cast<int>(luaL_checknumber(L, 3));
  int w = static_cast<int>(luaL_checknumber(L, 4));
  int h = static_cast<int>(luaL_checknumber(L, 5));
  std::string label = luaL_optstring(L, 6, "");
  bool filled = lua_toboolean(L, 7) != 0;
  int fontSize = std::clamp(static_cast<int>(luaL_optinteger(L, 8, 22)), 14, 40);
  int radius = std::clamp(static_cast<int>(luaL_optinteger(L, 9, 14)), 0, 40);
  ui::drawButton(*ctx->canvas, *ctx->fonts, *ctx->hits, id, x, y, w, h, label, filled,
                 IconKind::Sparkle, false, fontSize, radius);
  return 0;
}

int l_pill(lua_State* L) {
  auto* ctx = getCtx(L);
  if (!ctx || !ctx->canvas || !ctx->fonts) return 0;
  int x = static_cast<int>(luaL_checknumber(L, 1));
  int y = static_cast<int>(luaL_checknumber(L, 2));
  int w = static_cast<int>(luaL_checknumber(L, 3));
  int h = static_cast<int>(luaL_checknumber(L, 4));
  std::string label = luaL_optstring(L, 5, "");
  bool filled = lua_toboolean(L, 6) != 0;
  std::string hitId = luaL_optstring(L, 7, "");
  int fontSize = std::clamp(static_cast<int>(luaL_optinteger(L, 8, 21)), 12, 36);
  int rad = h / 2;
  ctx->canvas->fillRoundedRect(x, y, w, h, rad, filled ? color::BLACK : color::WHITE);
  ctx->canvas->drawRoundedRect(x, y, w, h, rad, filled ? color::BLACK : color::BORDER_MED, 2);
  FontStyle st = filled ? FontStyle::SansBold : FontStyle::SansRegular;
  int th = ctx->fonts->lineHeight(st, fontSize);
  ctx->fonts->drawText(*ctx->canvas, x + 8, y + (h - th) / 2, label,
                       {st, fontSize, filled ? color::WHITE : color::BLACK, TextAlign::Center, w - 16});
  if (!hitId.empty() && ctx->hits) ctx->hits->add(hitId, {x, y, w, h});
  return 0;
}

int l_badge(lua_State* L) {
  auto* ctx = getCtx(L);
  if (!ctx || !ctx->canvas || !ctx->fonts) {
    lua_pushinteger(L, 0);
    return 1;
  }
  int x = static_cast<int>(luaL_checknumber(L, 1));
  int y = static_cast<int>(luaL_checknumber(L, 2));
  std::string label = luaL_optstring(L, 3, "");
  bool filled = lua_isnoneornil(L, 4) ? true : (lua_toboolean(L, 4) != 0);
  int fontSize = std::clamp(static_cast<int>(luaL_optinteger(L, 5, 16)), 12, 28);
  int tw = ctx->fonts->measureText(label, FontStyle::SansBold, fontSize);
  int th = ctx->fonts->lineHeight(FontStyle::SansBold, fontSize);
  int bw = tw + 20;
  int bh = th + 8;
  ctx->canvas->fillRoundedRect(x, y, bw, bh, bh / 2, filled ? color::BLACK : color::SURFACE_ALT);
  if (!filled) ctx->canvas->drawRoundedRect(x, y, bw, bh, bh / 2, color::BORDER_MED, 1);
  ctx->fonts->drawText(*ctx->canvas, x + 10, y + 4, label,
                       {FontStyle::SansBold, fontSize, filled ? color::WHITE : color::INK_BODY, TextAlign::Left, 0});
  lua_pushinteger(L, bw);
  return 1;
}

int l_kpi(lua_State* L) {
  auto* ctx = getCtx(L);
  if (!ctx || !ctx->canvas || !ctx->fonts) return 0;
  int x = static_cast<int>(luaL_checknumber(L, 1));
  int y = static_cast<int>(luaL_checknumber(L, 2));
  int w = static_cast<int>(luaL_checknumber(L, 3));
  int h = static_cast<int>(luaL_checknumber(L, 4));
  const char* label = luaL_optstring(L, 5, "");
  const char* value = luaL_optstring(L, 6, "");
  const char* sub = luaL_optstring(L, 7, "");
  bool invert = lua_toboolean(L, 8) != 0;

  uint8_t bg = invert ? color::BLACK : color::SURFACE;
  uint8_t fg = invert ? color::WHITE : color::BLACK;
  uint8_t muted = invert ? color::BORDER_LIGHT : color::INK_MUTED;
  ctx->canvas->fillRoundedRect(x, y, w, h, 16, bg);
  ctx->canvas->drawRoundedRect(x, y, w, h, 16, invert ? color::BLACK : color::BORDER_LIGHT, 2);
  ctx->fonts->drawText(*ctx->canvas, x + 18, y + 12, label, {FontStyle::SansBold, 14, muted, TextAlign::Left, w - 36});
  ctx->fonts->drawText(*ctx->canvas, x + 18, y + 36, value, {FontStyle::SansBold, 28, fg, TextAlign::Left, w - 36});
  if (sub[0]) {
    ctx->fonts->drawText(*ctx->canvas, x + 18, y + h - 30, sub, {FontStyle::SansRegular, 15, muted, TextAlign::Left, w - 36});
  }
  return 0;
}

int l_divider(lua_State* L) {
  auto* ctx = getCtx(L);
  if (!ctx || !ctx->canvas) return 0;
  int x = static_cast<int>(luaL_checknumber(L, 1));
  int y = static_cast<int>(luaL_checknumber(L, 2));
  int w = static_cast<int>(luaL_checknumber(L, 3));
  uint8_t col = clampGray(luaL_optnumber(L, 4, color::BORDER_LIGHT));
  int th = std::clamp(static_cast<int>(luaL_optinteger(L, 5, 2)), 1, 8);
  ctx->canvas->drawLine(x, y, x + w, y, col, th);
  return 0;
}

int l_hit(lua_State* L) {
  auto* ctx = getCtx(L);
  if (!ctx || !ctx->hits) return 0;
  std::string id = luaL_checkstring(L, 1);
  int x = static_cast<int>(luaL_checknumber(L, 2));
  int y = static_cast<int>(luaL_checknumber(L, 3));
  int w = static_cast<int>(luaL_checknumber(L, 4));
  int h = static_cast<int>(luaL_checknumber(L, 5));
  ctx->hits->add(id, {x, y, w, h});
  return 0;
}

int l_rect(lua_State* L) {
  auto* ctx = getCtx(L);
  if (!ctx || !ctx->canvas) return 0;
  int x = static_cast<int>(luaL_checknumber(L, 1));
  int y = static_cast<int>(luaL_checknumber(L, 2));
  int w = static_cast<int>(luaL_checknumber(L, 3));
  int h = static_cast<int>(luaL_checknumber(L, 4));
  uint8_t col = clampGray(luaL_optnumber(L, 5, color::BLACK));
  bool filled = lua_isnoneornil(L, 6) ? true : (lua_toboolean(L, 6) != 0);
  int rad = std::clamp(static_cast<int>(luaL_optinteger(L, 7, 0)), 0, 64);
  int lw = std::clamp(static_cast<int>(luaL_optinteger(L, 8, 2)), 1, 10);
  if (filled) {
    if (rad > 0) ctx->canvas->fillRoundedRect(x, y, w, h, rad, col);
    else ctx->canvas->fillRect(x, y, w, h, col);
  } else {
    if (rad > 0) ctx->canvas->drawRoundedRect(x, y, w, h, rad, col, lw);
    else ctx->canvas->drawRect(x, y, w, h, col, lw);
  }
  return 0;
}

int l_circle(lua_State* L) {
  auto* ctx = getCtx(L);
  if (!ctx || !ctx->canvas) return 0;
  int cx = static_cast<int>(luaL_checknumber(L, 1));
  int cy = static_cast<int>(luaL_checknumber(L, 2));
  int r = static_cast<int>(luaL_checknumber(L, 3));
  uint8_t col = clampGray(luaL_optnumber(L, 4, color::BLACK));
  bool filled = lua_toboolean(L, 5) != 0;
  int lw = std::clamp(static_cast<int>(luaL_optinteger(L, 6, 2)), 1, 12);
  if (filled) ctx->canvas->fillCircle(cx, cy, r, col);
  else ctx->canvas->drawCircle(cx, cy, r, col, lw);
  return 0;
}

int l_dashed_circle(lua_State* L) {
  auto* ctx = getCtx(L);
  if (!ctx || !ctx->canvas) return 0;
  int cx = static_cast<int>(luaL_checknumber(L, 1));
  int cy = static_cast<int>(luaL_checknumber(L, 2));
  int r = static_cast<int>(luaL_checknumber(L, 3));
  uint8_t col = clampGray(luaL_optnumber(L, 4, color::BORDER_MED));
  int segs = std::clamp(static_cast<int>(luaL_optinteger(L, 5, 48)), 8, 120);
  drawDashedCircle(*ctx->canvas, cx, cy, r, col, segs);
  return 0;
}

int l_line(lua_State* L) {
  auto* ctx = getCtx(L);
  if (!ctx || !ctx->canvas) return 0;
  int x0 = static_cast<int>(luaL_checknumber(L, 1));
  int y0 = static_cast<int>(luaL_checknumber(L, 2));
  int x1 = static_cast<int>(luaL_checknumber(L, 3));
  int y1 = static_cast<int>(luaL_checknumber(L, 4));
  uint8_t col = clampGray(luaL_optnumber(L, 5, color::BLACK));
  int lw = std::clamp(static_cast<int>(luaL_optinteger(L, 6, 2)), 1, 12);
  ctx->canvas->drawLine(x0, y0, x1, y1, col, lw);
  return 0;
}

int l_sparkline(lua_State* L) {
  auto* ctx = getCtx(L);
  if (!ctx || !ctx->canvas) return 0;
  int x = static_cast<int>(luaL_checknumber(L, 1));
  int y = static_cast<int>(luaL_checknumber(L, 2));
  int w = static_cast<int>(luaL_checknumber(L, 3));
  int h = static_cast<int>(luaL_checknumber(L, 4));
  luaL_checktype(L, 5, LUA_TTABLE);
  uint8_t col = clampGray(luaL_optnumber(L, 6, color::BLACK));
  std::vector<double> vals;
  lua_Integer n = luaL_len(L, 5);
  for (lua_Integer i = 1; i <= n && i <= 128; ++i) {
    lua_rawgeti(L, 5, i);
    if (lua_isnumber(L, -1)) vals.push_back(lua_tonumber(L, -1));
    lua_pop(L, 1);
  }
  if (vals.size() < 2) return 0;
  auto [mnIt, mxIt] = std::minmax_element(vals.begin(), vals.end());
  double mn = *mnIt, mx = *mxIt;
  double span = std::max(0.0001, mx - mn);
  for (size_t i = 1; i < vals.size(); ++i) {
    int x0 = x + static_cast<int>((i - 1) * w / (vals.size() - 1));
    int x1 = x + static_cast<int>(i * w / (vals.size() - 1));
    int y0 = y + h - static_cast<int>(((vals[i - 1] - mn) / span) * (h - 6)) - 3;
    int y1 = y + h - static_cast<int>(((vals[i] - mn) / span) * (h - 6)) - 3;
    ctx->canvas->drawLine(x0, y0, x1, y1, col, 3);
  }
  return 0;
}

int l_bar_chart(lua_State* L) {
  auto* ctx = getCtx(L);
  if (!ctx || !ctx->canvas || !ctx->fonts) return 0;
  int x = static_cast<int>(luaL_checknumber(L, 1));
  int y = static_cast<int>(luaL_checknumber(L, 2));
  int w = static_cast<int>(luaL_checknumber(L, 3));
  int h = static_cast<int>(luaL_checknumber(L, 4));
  luaL_checktype(L, 5, LUA_TTABLE);
  struct Item { std::string label; double val; };
  std::vector<Item> items;
  lua_Integer n = luaL_len(L, 5);
  double maxVal = 0.0001;
  for (lua_Integer i = 1; i <= n && i <= 16; ++i) {
    lua_rawgeti(L, 5, i);
    if (lua_istable(L, -1)) {
      lua_getfield(L, -1, "label");
      std::string lbl = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
      lua_pop(L, 1);
      lua_getfield(L, -1, "value");
      double v = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : 0.0;
      lua_pop(L, 1);
      if (v > maxVal) maxVal = v;
      items.push_back({lbl, v});
    }
    lua_pop(L, 1);
  }
  if (items.empty()) return 0;
  int gap = 14;
  int bw = std::max(12, (w - gap * (static_cast<int>(items.size()) - 1)) / static_cast<int>(items.size()));
  int chartH = h - 34;
  ctx->canvas->drawLine(x, y + chartH, x + w, y + chartH, color::BORDER_MED, 2);
  for (size_t i = 0; i < items.size(); ++i) {
    int bx = x + static_cast<int>(i) * (bw + gap);
    int bh = std::max(4, static_cast<int>((std::max(0.0, items[i].val) / maxVal) * (chartH - 12)));
    ctx->canvas->fillRoundedRect(bx, y + chartH - bh, bw, bh, 6, color::BLACK);
    ctx->fonts->drawText(*ctx->canvas, bx, y + chartH + 6, items[i].label,
                         {FontStyle::SansRegular, 16, color::INK_MUTED, TextAlign::Center, bw});
  }
  return 0;
}

int l_radar_scope(lua_State* L) {
  auto* ctx = getCtx(L);
  if (!ctx || !ctx->canvas || !ctx->fonts) return 0;
  int cx = static_cast<int>(luaL_checknumber(L, 1));
  int cy = static_cast<int>(luaL_checknumber(L, 2));
  int r = static_cast<int>(luaL_checknumber(L, 3));
  Canvas& c = *ctx->canvas;
  const FontEngine& f = *ctx->fonts;

  // Soft parchment bezel & pure white radar interior
  c.fillCircle(cx, cy, r + 14, color::SURFACE);
  c.drawCircle(cx, cy, r + 14, color::BORDER_LIGHT, 2);
  c.fillCircle(cx, cy, r, color::WHITE);
  c.drawCircle(cx, cy, r, color::BLACK, 3);

  // Subtle crosshairs
  c.drawLine(cx - r, cy, cx + r, cy, color::BORDER_LIGHT, 1);
  c.drawLine(cx, cy - r, cx, cy + r, color::BORDER_LIGHT, 1);
  // Diagonal faint axes (45 deg)
  int dr = static_cast<int>(r * 0.7071);
  c.drawLine(cx - dr, cy - dr, cx + dr, cy + dr, color::SURFACE_ALT, 1);
  c.drawLine(cx - dr, cy + dr, cx + dr, cy - dr, color::SURFACE_ALT, 1);

  // Concentric range rings with labels along NE 45° axis
  std::vector<std::string> labels;
  if (lua_istable(L, 4)) {
    lua_Integer n = luaL_len(L, 4);
    for (lua_Integer i = 1; i <= n && i <= 6; ++i) {
      lua_rawgeti(L, 4, i);
      if (lua_isstring(L, -1)) labels.emplace_back(lua_tostring(L, -1));
      lua_pop(L, 1);
    }
  }
  size_t rings = labels.empty() ? 3 : labels.size();
  for (size_t i = 1; i <= rings; ++i) {
    int rr = static_cast<int>(r * static_cast<double>(i) / static_cast<double>(rings));
    if (i < rings) {
      drawDashedCircle(c, cx, cy, rr, color::BORDER_MED, static_cast<int>(std::max<size_t>(24, i * 24)));
    }
    if (!labels.empty()) {
      int lx = cx + static_cast<int>(rr * 0.7071) - 18;
      int ly = cy - static_cast<int>(rr * 0.7071) - 10;
      c.fillRoundedRect(lx - 4, ly - 2, 62, 22, 6, color::WHITE);
      f.drawText(c, lx, ly, labels[i - 1], {FontStyle::SansBold, 14, color::INK_MUTED, TextAlign::Left, 60});
    }
  }

  // Compass degree ticks (every 30°)
  for (int deg = 0; deg < 360; deg += 30) {
    double rad = deg * kPi / 180.0;
    bool cardinal = (deg % 90 == 0);
    int inner = cardinal ? (r - 12) : (r - 7);
    int x0 = cx + static_cast<int>(std::lround(std::sin(rad) * inner));
    int y0 = cy - static_cast<int>(std::lround(std::cos(rad) * inner));
    int x1 = cx + static_cast<int>(std::lround(std::sin(rad) * r));
    int y1 = cy - static_cast<int>(std::lround(std::cos(rad) * r));
    c.drawLine(x0, y0, x1, y1, color::BLACK, cardinal ? 3 : 2);
  }

  // Crisp cardinal labels N / E / S / W
  auto drawCard = [&](int tx, int ty, const char* txt) {
    c.fillCircle(tx, ty, 15, color::WHITE);
    f.drawText(c, tx - 14, ty - 11, txt, {FontStyle::SansBold, 18, color::BLACK, TextAlign::Center, 28});
  };
  drawCard(cx, cy - r + 18, "N");
  drawCard(cx + r - 18, cy, "E");
  drawCard(cx, cy + r - 18, "S");
  drawCard(cx - r + 18, cy, "W");

  // Home marker reticle at exact center
  c.fillCircle(cx, cy, 8, color::WHITE);
  c.drawCircle(cx, cy, 8, color::BLACK, 2);
  c.fillCircle(cx, cy, 3, color::BLACK);
  return 0;
}

int l_aircraft_icon(lua_State* L) {
  auto* ctx = getCtx(L);
  if (!ctx || !ctx->canvas) return 0;
  int cx = static_cast<int>(luaL_checknumber(L, 1));
  int cy = static_cast<int>(luaL_checknumber(L, 2));
  int size = std::clamp(static_cast<int>(luaL_optinteger(L, 3, 28)), 12, 80);
  double heading = luaL_optnumber(L, 4, 0.0);
  bool filled = lua_isnoneornil(L, 5) ? true : (lua_toboolean(L, 5) != 0);
  bool selected = lua_toboolean(L, 6) != 0;
  drawAircraftVector(*ctx->canvas, cx, cy, size, heading, filled, selected);
  return 0;
}

int l_arrow(lua_State* L) {
  auto* ctx = getCtx(L);
  if (!ctx || !ctx->canvas) return 0;
  int cx = static_cast<int>(luaL_checknumber(L, 1));
  int cy = static_cast<int>(luaL_checknumber(L, 2));
  double len = luaL_checknumber(L, 3);
  double deg = luaL_checknumber(L, 4);
  uint8_t col = clampGray(luaL_optnumber(L, 5, color::BLACK));
  int lw = std::clamp(static_cast<int>(luaL_optinteger(L, 6, 3)), 1, 8);
  double rad = deg * kPi / 180.0;
  int ex = cx + static_cast<int>(std::lround(std::sin(rad) * len));
  int ey = cy - static_cast<int>(std::lround(std::cos(rad) * len));
  ctx->canvas->drawLine(cx, cy, ex, ey, col, lw);
  double headLen = std::max(8.0, len * 0.25);
  for (double off : {-150.0, 150.0}) {
    double hr = (deg + off) * kPi / 180.0;
    int hx = ex + static_cast<int>(std::lround(std::sin(hr) * headLen));
    int hy = ey - static_cast<int>(std::lround(std::cos(hr) * headLen));
    ctx->canvas->drawLine(ex, ey, hx, hy, col, lw);
  }
  return 0;
}

int l_qr(lua_State* L) {
  auto* ctx = getCtx(L);
  if (!ctx || !ctx->canvas) return 0;
  int x = static_cast<int>(luaL_checknumber(L, 1));
  int y = static_cast<int>(luaL_checknumber(L, 2));
  int sz = std::clamp(static_cast<int>(luaL_checknumber(L, 3)), 80, 600);
  const char* text = luaL_optstring(L, 4, "");
  ctx->canvas->drawQrCode(x, y, sz, text);
  return 0;
}

// Minimal safe os.* subset (no execute, remove, rename, tmpname, exit, getenv)
int l_os_time(lua_State* L) { return l_now(L); }
int l_os_difftime(lua_State* L) {
  lua_pushnumber(L, luaL_checknumber(L, 1) - luaL_checknumber(L, 2));
  return 1;
}
int l_os_clock(lua_State* L) {
  lua_pushnumber(L, static_cast<lua_Number>(std::clock()) / static_cast<lua_Number>(CLOCKS_PER_SEC));
  return 1;
}
int l_os_date(lua_State* L) {
  const char* fmt = luaL_optstring(L, 1, "%Y-%m-%d %H:%M:%S");
  std::time_t t = lua_isnoneornil(L, 2) ? std::time(nullptr) : static_cast<std::time_t>(luaL_checkinteger(L, 2));
  struct tm lt {};
#if defined(_WIN32)
  localtime_s(&lt, &t);
#else
  localtime_r(&t, &lt);
#endif
  char buf[128];
  std::strftime(buf, sizeof(buf), fmt, &lt);
  lua_pushstring(L, buf);
  return 1;
}

void registerClaraSdk(lua_State* L) {
  static const luaL_Reg kFuncs[] = {
      {"config_get", l_config_get},
      {"config_set", l_config_set},
      {"http_get", l_http_get},
      {"http_post_json", l_http_post_json},
      {"json_decode", l_json_decode},
      {"json_encode", l_json_encode},
      {"url_encode", l_url_encode},
      {"geocode", l_geocode},
      {"haversine_km", l_haversine_km},
      {"now", l_now},
      {"time_str", l_time_str},
      {"log", l_log},
      {"toast", l_toast},
      {"request_fetch", l_request_fetch},
      {"request_setup", l_request_setup},
      {"clear", l_clear},
      {"text", l_text},
      {"wrap_text", l_wrap_text},
      {"measure_text", l_measure_text},
      {"card", l_card},
      {"button", l_button},
      {"pill", l_pill},
      {"badge", l_badge},
      {"kpi", l_kpi},
      {"divider", l_divider},
      {"hit", l_hit},
      {"rect", l_rect},
      {"circle", l_circle},
      {"dashed_circle", l_dashed_circle},
      {"line", l_line},
      {"sparkline", l_sparkline},
      {"bar_chart", l_bar_chart},
      {"radar_scope", l_radar_scope},
      {"aircraft_icon", l_aircraft_icon},
      {"arrow", l_arrow},
      {"qr", l_qr},
      {nullptr, nullptr},
  };
  luaL_newlib(L, kFuncs);

  auto setInt = [&](const char* k, int v) {
    lua_pushinteger(L, v);
    lua_setfield(L, -2, k);
  };
  setInt("W", Canvas::WIDTH);
  setInt("H", Canvas::HEIGHT);
  setInt("TOP", 88);
  setInt("BOTTOM", 1312);
  setInt("SAFE_H", 1224);
  setInt("WHITE", color::WHITE);
  setInt("SURFACE", color::SURFACE);
  setInt("SURFACE_ALT", color::SURFACE_ALT);
  setInt("BORDER", color::BORDER_LIGHT);
  setInt("BORDER_DARK", color::BORDER_MED);
  setInt("MUTED", color::INK_MUTED);
  setInt("INK", color::INK_BODY);
  setInt("BLACK", color::BLACK);

  lua_setglobal(L, "clara");
}

void openSafeLibs(lua_State* L) {
  static const luaL_Reg kSafeLibs[] = {
      {LUA_GNAME, luaopen_base},
      {LUA_TABLIBNAME, luaopen_table},
      {LUA_STRLIBNAME, luaopen_string},
      {LUA_UTF8LIBNAME, luaopen_utf8},
      {LUA_MATHLIBNAME, luaopen_math},
      {nullptr, nullptr},
  };
  for (const luaL_Reg* lib = kSafeLibs; lib->func != nullptr; ++lib) {
    luaL_requiref(L, lib->name, lib->func, 1);
    lua_pop(L, 1);
  }
  // Remove unsafe file-loading globals
  lua_pushnil(L);
  lua_setglobal(L, "dofile");
  lua_pushnil(L);
  lua_setglobal(L, "loadfile");

  // Register safe minimal os.* table
  static const luaL_Reg kSafeOs[] = {
      {"time", l_os_time},
      {"date", l_os_date},
      {"difftime", l_os_difftime},
      {"clock", l_os_clock},
      {nullptr, nullptr},
  };
  luaL_newlib(L, kSafeOs);
  lua_setglobal(L, "os");
}

std::map<std::string, std::string> readStringMapJson(const fs::path& p) {
  std::map<std::string, std::string> out;
  std::string raw;
  if (!readFileAll(p, raw)) return out;
  JsonDocument doc;
  if (deserializeJson(doc, raw) != DeserializationError::Ok || !doc.is<JsonObjectConst>()) return out;
  for (JsonPairConst kv : doc.as<JsonObjectConst>()) {
    if (kv.value().is<const char*>()) out[kv.key().c_str()] = kv.value().as<const char*>();
    else if (kv.value().is<int64_t>()) out[kv.key().c_str()] = std::to_string(kv.value().as<int64_t>());
    else if (kv.value().is<double>()) out[kv.key().c_str()] = std::to_string(kv.value().as<double>());
    else if (kv.value().is<bool>()) out[kv.key().c_str()] = kv.value().as<bool>() ? "true" : "false";
  }
  return out;
}

bool writeStringMapJson(const fs::path& p, const std::map<std::string, std::string>& map) {
  JsonDocument doc;
  JsonObject obj = doc.to<JsonObject>();
  for (const auto& kv : map) obj[kv.first] = kv.second;
  std::string out;
  serializeJsonPretty(doc, out);
  out.push_back('\n');
  return writeFileAll(p, out);
}

}  // namespace

// ============================================================================
// Static bundle helpers
// ============================================================================

std::string VibeRuntime::sanitizeAppId(const std::string& raw) {
  std::string out;
  for (unsigned char c : raw) {
    if (std::isalnum(c)) out.push_back(static_cast<char>(std::tolower(c)));
    else if (c == '-' || c == '_' || c == ' ') {
      if (!out.empty() && out.back() != '-') out.push_back('-');
    }
  }
  while (!out.empty() && (out.back() == '-' || out.back() == '_')) out.pop_back();
  if (out.size() > 40) out.resize(40);
  if (out.empty()) out = "vibe-app";
  return out;
}

std::string VibeRuntime::appsRootDir(const std::string& dataDir) {
  return (fs::path(dataDir) / "apps").string();
}

std::string VibeRuntime::appDir(const std::string& dataDir, const std::string& appId) {
  return (fs::path(dataDir) / "apps" / sanitizeAppId(appId)).string();
}

bool VibeRuntime::loadManifest(const std::string& dataDir, const std::string& appId,
                               VibeAppManifest& out) {
  out = {};
  std::string raw;
  if (!readFileAll(fs::path(appDir(dataDir, appId)) / "manifest.json", raw)) return false;
  JsonDocument doc;
  if (deserializeJson(doc, raw) != DeserializationError::Ok || !doc.is<JsonObjectConst>()) return false;
  out.id = sanitizeAppId(doc["id"] | appId.c_str());
  out.name = doc["name"] | out.id.c_str();
  out.subtitle = doc["subtitle"] | "";
  out.description = doc["description"] | "";
  out.prompt = doc["prompt"] | "";
  out.author = doc["author"] | "Vibe Studio";
  out.version = doc["version"] | "1.0";
  int rsec = doc["refreshSec"] | 0;
  out.refreshSec = (rsec <= 0) ? 0 : std::max(10, rsec);
  if (doc["fields"].is<JsonArrayConst>()) {
    for (JsonObjectConst fo : doc["fields"].as<JsonArrayConst>()) {
      VibeField f;
      f.key = fo["key"] | "";
      if (f.key.empty()) continue;
      f.label = fo["label"] | f.key.c_str();
      f.type = fo["type"] | "text";
      f.defaultVal = fo["default"] | "";
      f.placeholder = fo["placeholder"] | "";
      f.required = fo["required"] | false;
      if (fo["options"].is<JsonArrayConst>()) {
        for (JsonVariantConst ov : fo["options"].as<JsonArrayConst>()) {
          if (ov.is<const char*>()) f.options.emplace_back(ov.as<const char*>());
        }
      }
      out.fields.push_back(std::move(f));
    }
  }
  return true;
}

bool VibeRuntime::loadLuaSource(const std::string& dataDir, const std::string& appId,
                                std::string& out) {
  return readFileAll(fs::path(appDir(dataDir, appId)) / "app.lua", out);
}

bool VibeRuntime::saveAppBundle(const std::string& dataDir, const VibeAppManifest& manifest,
                                const std::string& luaCode) {
  std::string id = sanitizeAppId(manifest.id);
  fs::path dir = fs::path(dataDir) / "apps" / id;
  JsonDocument doc;
  doc["id"] = id;
  doc["name"] = manifest.name.empty() ? id : manifest.name;
  doc["subtitle"] = manifest.subtitle;
  doc["description"] = manifest.description;
  doc["prompt"] = manifest.prompt;
  doc["author"] = manifest.author;
  doc["version"] = manifest.version;
  doc["refreshSec"] = (manifest.refreshSec <= 0) ? 0 : std::max(10, manifest.refreshSec);
  JsonArray arr = doc["fields"].to<JsonArray>();
  for (const auto& f : manifest.fields) {
    JsonObject fo = arr.add<JsonObject>();
    fo["key"] = f.key;
    fo["label"] = f.label;
    fo["type"] = f.type;
    fo["default"] = f.defaultVal;
    fo["placeholder"] = f.placeholder;
    fo["required"] = f.required;
    if (!f.options.empty()) {
      JsonArray opts = fo["options"].to<JsonArray>();
      for (const auto& o : f.options) opts.add(o);
    }
  }
  std::string manifestJson;
  serializeJsonPretty(doc, manifestJson);
  manifestJson.push_back('\n');
  if (!writeFileAll(dir / "manifest.json", manifestJson)) return false;
  return writeFileAll(dir / "app.lua", luaCode);
}

bool VibeRuntime::deleteApp(const std::string& dataDir, const std::string& appId) {
  std::error_code ec;
  fs::path dir = appDir(dataDir, appId);
  if (!fs::exists(dir, ec)) return false;
  return fs::remove_all(dir, ec) > 0;
}

std::map<std::string, std::string> VibeRuntime::loadConfig(const std::string& dataDir,
                                                           const std::string& appId) {
  return readStringMapJson(fs::path(appDir(dataDir, appId)) / "config.json");
}

bool VibeRuntime::saveConfig(const std::string& dataDir, const std::string& appId,
                             const std::map<std::string, std::string>& cfg) {
  return writeStringMapJson(fs::path(appDir(dataDir, appId)) / "config.json", cfg);
}

std::map<std::string, std::string> VibeRuntime::loadSecrets(const std::string& dataDir,
                                                            const std::string& appId) {
  return readStringMapJson(fs::path(appDir(dataDir, appId)) / "secrets.json");
}

bool VibeRuntime::saveSecrets(const std::string& dataDir, const std::string& appId,
                              const std::map<std::string, std::string>& secrets) {
  return writeStringMapJson(fs::path(appDir(dataDir, appId)) / "secrets.json", secrets);
}

bool VibeRuntime::hasMissingRequiredFields(const VibeAppManifest& manifest,
                                           const std::map<std::string, std::string>& cfg,
                                           const std::map<std::string, std::string>& secrets) {
  for (const auto& f : manifest.fields) {
    if (!f.required) continue;
    std::string val;
    if (f.type == "secret") {
      auto it = secrets.find(f.key);
      if (it != secrets.end()) val = it->second;
    } else {
      auto it = cfg.find(f.key);
      if (it != cfg.end()) val = it->second;
    }
    if (val.empty()) val = f.defaultVal;
    if (val.empty()) return true;
  }
  return false;
}

std::vector<VibeAppSummary> VibeRuntime::listApps(const std::string& dataDir) {
  std::vector<VibeAppSummary> out;
  fs::path root = appsRootDir(dataDir);
  std::error_code ec;
  if (!fs::is_directory(root, ec)) return out;
  for (const auto& e : fs::directory_iterator(root, ec)) {
    if (!e.is_directory(ec)) continue;
    std::string id = e.path().filename().string();
    VibeAppManifest m;
    if (!loadManifest(dataDir, id, m)) continue;
    auto cfg = loadConfig(dataDir, id);
    auto sec = loadSecrets(dataDir, id);
    out.push_back({m.id, m.name, m.subtitle, m.refreshSec, hasMissingRequiredFields(m, cfg, sec)});
  }
  std::sort(out.begin(), out.end(), [](const VibeAppSummary& a, const VibeAppSummary& b) {
    return a.name < b.name;
  });
  return out;
}

// ============================================================================
// VM Lifecycle
// ============================================================================

VibeRuntime::~VibeRuntime() {
  close();
}

void VibeRuntime::setPlatform(Platform* platform) {
  std::lock_guard<std::mutex> lock(vmMutex_);
  ctx_.platform = platform;
}

void VibeRuntime::close() {
  std::lock_guard<std::mutex> lock(vmMutex_);
  if (L_) {
    lua_close(L_);
    L_ = nullptr;
  }
}

void VibeRuntime::resetWatchdog() {
  ctx_.hookTicks = 0;
  if (L_) {
    lua_sethook(L_, watchdogHook, LUA_MASKCOUNT, kWatchdogStep);
  }
}

bool VibeRuntime::initVm() {
  if (L_) {
    lua_close(L_);
    L_ = nullptr;
  }
  L_ = luaL_newstate();
  if (!L_) {
    lastError_ = "Failed to allocate Lua 5.4 VM";
    return false;
  }
  openSafeLibs(L_);
  lua_pushlightuserdata(L_, &ctx_);
  lua_setfield(L_, LUA_REGISTRYINDEX, kCtxRegistryKey);
  registerClaraSdk(L_);
  return true;
}

bool VibeRuntime::callGlobalFn(const char* name, int nargs, std::string& errOut) {
  if (!L_) return false;
  lua_getglobal(L_, name);
  if (!lua_isfunction(L_, -1)) {
    lua_pop(L_, 1 + nargs);
    return true;  // optional callback
  }
  if (nargs > 0) lua_insert(L_, -(nargs + 1));
  resetWatchdog();
  int rc = lua_pcall(L_, nargs, 0, 0);
  if (rc != LUA_OK) {
    const char* msg = lua_tostring(L_, -1);
    errOut = msg ? msg : "Lua runtime error";
    lua_pop(L_, 1);
    return false;
  }
  return true;
}

bool VibeRuntime::loadApp(const std::string& dataDir, const std::string& appId) {
  std::lock_guard<std::mutex> lock(vmMutex_);
  lastError_.clear();
  VibeAppManifest m;
  if (!loadManifest(dataDir, appId, m)) {
    lastError_ = "Manifest missing for app: " + appId;
    return false;
  }
  std::string luaCode;
  if (!loadLuaSource(dataDir, appId, luaCode)) {
    lastError_ = "app.lua missing for app: " + appId;
    return false;
  }

  manifest_ = m;
  activeAppId_ = m.id;
  Platform* savedPlat = ctx_.platform;
  ctx_ = {};
  ctx_.platform = savedPlat;
  ctx_.dataDir = dataDir;
  ctx_.appId = m.id;
  ctx_.manifest = m;
  ctx_.config = loadConfig(dataDir, m.id);
  ctx_.secrets = loadSecrets(dataDir, m.id);
  ctx_.dryRun = false;

  if (!initVm()) return false;
  resetWatchdog();
  if (luaL_loadbuffer(L_, luaCode.data(), luaCode.size(), "app.lua") != LUA_OK) {
    lastError_ = lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "Lua syntax error";
    lua_pop(L_, 1);
    return false;
  }
  if (lua_pcall(L_, 0, 0, 0) != LUA_OK) {
    lastError_ = lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "Lua load error";
    lua_pop(L_, 1);
    return false;
  }
  if (!callGlobalFn("init", 0, lastError_)) {
    return false;
  }
  return true;
}

bool VibeRuntime::reloadConfigFromDisk() {
  std::lock_guard<std::mutex> lock(vmMutex_);
  if (ctx_.dataDir.empty() || ctx_.appId.empty()) return false;
  ctx_.config = loadConfig(ctx_.dataDir, ctx_.appId);
  ctx_.secrets = loadSecrets(ctx_.dataDir, ctx_.appId);
  return true;
}

bool VibeRuntime::runFetch() {
  std::lock_guard<std::mutex> lock(vmMutex_);
  if (!L_) return false;
  std::string err;
  if (!callGlobalFn("fetch", 0, err)) {
    lastError_ = err;
    return false;
  }
  lastError_.clear();
  return true;
}

bool VibeRuntime::runRender(Canvas& canvas, FontEngine& fonts, UiRegistry& hits) {
  std::lock_guard<std::mutex> lock(vmMutex_);
  if (!L_) return false;
  ctx_.canvas = &canvas;
  ctx_.fonts = &fonts;
  ctx_.hits = &hits;
  canvas.pushClip({0, 84, Canvas::WIDTH, 1228});
  std::string err;
  bool ok = callGlobalFn("render", 0, err);
  canvas.popClip();
  ctx_.canvas = nullptr;
  ctx_.fonts = nullptr;
  ctx_.hits = nullptr;
  if (!ok) {
    lastError_ = err;
    return false;
  }
  return true;
}

bool VibeRuntime::runTap(const std::string& hitId, int x, int y) {
  std::lock_guard<std::mutex> lock(vmMutex_);
  if (!L_) return false;
  lua_pushstring(L_, hitId.c_str());
  lua_pushinteger(L_, x);
  lua_pushinteger(L_, y);
  std::string err;
  if (!callGlobalFn("on_tap", 3, err)) {
    lastError_ = err;
    return false;
  }
  return true;
}

bool VibeRuntime::runSwipe(const std::string& dir) {
  std::lock_guard<std::mutex> lock(vmMutex_);
  if (!L_) return false;
  lua_pushstring(L_, dir.c_str());
  std::string err;
  if (!callGlobalFn("on_swipe", 1, err)) {
    lastError_ = err;
    return false;
  }
  return true;
}

bool VibeRuntime::runEval(const std::string& luaCode, std::string& errOut) {
  std::lock_guard<std::mutex> lock(vmMutex_);
  if (!L_) {
    errOut = "VM not initialized";
    return false;
  }
  resetWatchdog();
  if (luaL_loadbuffer(L_, luaCode.data(), luaCode.size(), "eval") != LUA_OK) {
    errOut = lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "Eval syntax error";
    lua_pop(L_, 1);
    return false;
  }
  if (lua_pcall(L_, 0, 0, 0) != LUA_OK) {
    errOut = lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "Eval runtime error";
    lua_pop(L_, 1);
    return false;
  }
  return true;
}

bool VibeRuntime::dryRunScript(const std::string& luaCode,
                               const VibeAppManifest& manifest,
                               const std::map<std::string, std::string>& cfg,
                               Canvas& scratchCanvas,
                               FontEngine& fonts,
                               std::string& errOut) {
  errOut.clear();
  VibeRuntime vm;
  vm.ctx_.manifest = manifest;
  vm.ctx_.config = cfg;
  vm.ctx_.dryRun = true;
  if (!vm.initVm()) {
    errOut = vm.lastError_;
    return false;
  }
  vm.resetWatchdog();
  if (luaL_loadbuffer(vm.L_, luaCode.data(), luaCode.size(), "app.lua") != LUA_OK) {
    errOut = lua_tostring(vm.L_, -1) ? lua_tostring(vm.L_, -1) : "Syntax error";
    lua_pop(vm.L_, 1);
    return false;
  }
  if (lua_pcall(vm.L_, 0, 0, 0) != LUA_OK) {
    errOut = lua_tostring(vm.L_, -1) ? lua_tostring(vm.L_, -1) : "Top-level error";
    lua_pop(vm.L_, 1);
    return false;
  }
  if (!vm.callGlobalFn("init", 0, errOut)) return false;

  // Verify render() exists and runs cleanly
  lua_getglobal(vm.L_, "render");
  bool hasRender = lua_isfunction(vm.L_, -1);
  lua_pop(vm.L_, 1);
  if (!hasRender) {
    errOut = "Missing required render() function";
    return false;
  }
  UiRegistry scratchHits;
  vm.ctx_.canvas = &scratchCanvas;
  vm.ctx_.fonts = &fonts;
  vm.ctx_.hits = &scratchHits;
  scratchCanvas.pushClip({0, 84, Canvas::WIDTH, 1228});
  bool ok = vm.callGlobalFn("render", 0, errOut);
  scratchCanvas.popClip();
  return ok;
}

bool VibeRuntime::consumeNeedsFetch() {
  std::lock_guard<std::mutex> lock(vmMutex_);
  bool v = ctx_.needsFetch;
  ctx_.needsFetch = false;
  return v;
}

bool VibeRuntime::consumeNeedsSetup() {
  std::lock_guard<std::mutex> lock(vmMutex_);
  bool v = ctx_.needsSetup;
  ctx_.needsSetup = false;
  return v;
}

std::string VibeRuntime::consumeToast() {
  std::lock_guard<std::mutex> lock(vmMutex_);
  std::string t = std::move(ctx_.pendingToast);
  ctx_.pendingToast.clear();
  return t;
}

}  // namespace clara
