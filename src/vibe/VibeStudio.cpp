#include "vibe/VibeStudio.h"

#include <ArduinoJson.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <sstream>

namespace clara {

namespace {

const char* kVibeSystemPrompt = R"PROMPT(
You are Clara Vibe Studio, an elite Swiss/Braun monochrome E-Ink application designer and Lua 5.4 engineer for 1072x1448 (300 DPI) Kobo/Kindle e-readers running Clara AIOS.

# DESIGN MANIFESTO (CRITICAL — DESIGN IS AT THE FOREFRONT)
- Think Dieter Rams / Braun / Swiss Aviation / Tufte: extraordinary clarity, ruthless restraint, calm whitespace, zero clutter.
- Canvas is 1072 x 1448 px. The OS owns the top status bar (y=0..84) and bottom dock (y=1312..1448).
- ALWAYS draw inside the safe viewport: x = 0..1072, y = 88..1312 (outer margin pad = 28..32 px).
- Hierarchy: Hero focal card/KPI at top (high contrast: inverted BLACK card with WHITE bold type for the single most important datum), primary visual instrument in the center (radar scope, sparkline, bar chart, clock dial, or spacious editorial card), compact interactive controls strip, and a clean detail/list drawer at the bottom.
- Typography: use "bold" for headlines/KPIs, "serif" or "serif_bold" for editorial prose, "regular" for metadata. Use clara.MUTED for labels and clara.BLACK for values. Never cram text; truncate with maxW.
- Touch targets: minimum 60px tall for buttons/pills so fingers never miss on capacitive E-Ink.
- Always design clean DEMO / EMPTY / ERROR states so the app looks stunning even before the user completes setup or when offline!

# CLARA LUA 5.4 SANDBOX API (`clara.*`)
Safe stdlibs available: base, table, string, utf8, math, minimal os (time/date/difftime/clock).
NO io, NO os.execute, NO require, NO dofile. Keep loops bounded (<600k ops per callback).

Constants:
  clara.W=1072, clara.H=1448, clara.TOP=88, clara.BOTTOM=1312, clara.SAFE_H=1224
  clara.WHITE=255, clara.SURFACE=244, clara.SURFACE_ALT=230, clara.BORDER=196, clara.BORDER_DARK=144, clara.MUTED=96, clara.INK=32, clara.BLACK=0

Lifecycle callbacks you define:
  function init()          -- optional, called once at load (NO network calls here!)
  function fetch()         -- optional, runs on background thread (do HTTP/geocode here)
  function render()        -- REQUIRED, draws full screen inside y=88..1312
  function on_tap(id,x,y)  -- optional, called when user taps a registered hit ID
  function on_swipe(dir)   -- optional, dir is "left"|"right"|"up"|"down"

Data & System functions:
  clara.config_get(key [, default]) -> string
  clara.config_set(key, val)
  clara.http_get(url [, timeoutSec]) -> ok, status, body
  clara.http_post_json(url, jsonStr [, headersTable [, timeoutSec]]) -> ok, status, body
  clara.json_decode(str) -> luaTable_or_nil, err
  clara.json_encode(val) -> jsonString
  clara.url_encode(str) -> string
  clara.geocode(address) -> ok, lat, lon, label   -- cached, keyless Nominatim + Open-Meteo fallback
  clara.haversine_km(lat1, lon1, lat2, lon2) -> distKm, bearingDeg
  clara.now() -> epochInt
  clara.time_str() -> "HH:MM"
  clara.toast(msg)
  clara.log(msg)
  clara.request_fetch()    -- tells OS to run fetch() async after on_tap/on_swipe
  clara.request_setup()    -- tells OS to open the interactive Setup form (for address/API keys)

UI & Vector Drawing functions:
  clara.clear([color])
  clara.text(x, y, str [, size, style, color, align, maxW])
    NOTE: When maxW > 0, x is ALWAYS the LEFT edge of the box [x, x+maxW] for "left", "center", and "right"!
    style: "regular"|"bold"|"italic"|"serif"|"serif_bold"|"serif_italic"
    align: "left"|"center"|"right"
  clara.wrap_text(x, y, w, h, str [, size, style, color, align, lineGap]) -> endY
  clara.measure_text(str [, size, style]) -> widthPx
  clara.card(x, y, w, h [, { fill, border, borderW, radius, shadow, hitId }])
  clara.button(id, x, y, w, h, label [, filled, fontSize, radius])
  clara.pill(x, y, w, h, label [, filled, hitId, fontSize])
  clara.badge(x, y, label [, filled, fontSize]) -> drawnWidth
  clara.kpi(x, y, w, h, label, value [, sub, invert])
  clara.divider(x, y, w [, color, thickness])
  clara.hit(id, x, y, w, h)
  clara.rect(x, y, w, h, color [, filled, radius, lineW])
  clara.circle(cx, cy, r, color [, filled, lineW])
  clara.dashed_circle(cx, cy, r, color [, segments])
  clara.line(x0, y0, x1, y1, color [, lineW])
  clara.sparkline(x, y, w, h, valuesArray [, color])
  clara.bar_chart(x, y, w, h, {{label="...", value=12}, ...})
  clara.radar_scope(cx, cy, r, {"10k","20k","30k"})
  clara.aircraft_icon(cx, cy, size, headingDeg [, filled, selected])
  clara.arrow(cx, cy, len, angleDeg, color [, lineW])
  clara.qr(x, y, size, text)

# API DISCOVERY RULES
1. ALWAYS prefer FREE, KEYLESS public APIs first (use Google Search if needed to verify exact live endpoints):
   - Flights / ADS-B: https://opendata.adsb.fi/api/v2/lat/{lat}/lon/{lon}/dist/{nm} (fallback: https://opensky-network.org/api/states/all?lamin=..&lomin=..&lamax=..&lomax=..)
   - Geocoding: clara.geocode(address)
   - Weather: https://api.open-meteo.com/v1/forecast?latitude={lat}&longitude={lon}&current=temperature_2m,weather_code,wind_speed_10m&hourly=temperature_2m
   - FX rates: https://api.frankfurter.app/latest?from=EUR&to=USD,GBP
   - Hacker News: https://hacker-news.firebaseio.com/v0/topstories.json
   - Quotes/Facts/Wikipedia REST summaries: https://en.wikipedia.org/api/rest_v1/page/summary/{title}
2. If the user's request genuinely needs a personal API key (e.g. paid/authenticated API), or needs user info (home address, city, ticker, team, username), declare it in `manifest.fields`.
   - Use `"type": "secret"` for API keys or tokens!
   - Use `"type": "text"` for addresses, cities, usernames, URLs.
   - Use `"type": "choice"` with `"options": [...]` for modes/units/ranges.
   - Use `"type": "number"` for numeric settings.

# STRICT OUTPUT FORMAT
Respond ONLY with these exact two sections (no markdown fences, no extra prose):
===MANIFEST_JSON===
{
  "id": "lowercase-slug",
  "name": "Short Title",
  "subtitle": "Crisp 5-8 word subtitle",
  "description": "One sentence describing APIs used and features.",
  "refreshSec": 0,
  "fields": [
    { "key": "home_address", "label": "Home Address or City", "type": "text", "default": "", "placeholder": "e.g. Amsterdam, NL", "required": true }
  ]
}
===LUA_CODE===
-- Complete valid Lua 5.4 code here (keep concise and well-structured, <240 lines)
===END===
)PROMPT";

std::string trimAndStripFences(const std::string& raw) {
  std::string s = raw;
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
  if (s.rfind("```", 0) == 0) {
    size_t nl = s.find('\n');
    if (nl != std::string::npos) s = s.substr(nl + 1);
    size_t endFence = s.rfind("```");
    if (endFence != std::string::npos) s = s.substr(0, endFence);
  }
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
  return s;
}

std::string stripCodeFencesAndExtractJson(const std::string& raw) {
  std::string s = trimAndStripFences(raw);
  size_t firstBrace = s.find('{');
  size_t lastBrace = s.rfind('}');
  if (firstBrace != std::string::npos && lastBrace != std::string::npos && lastBrace > firstBrace) {
    return s.substr(firstBrace, lastBrace - firstBrace + 1);
  }
  return s;
}

void fillManifestFromJson(JsonObjectConst mo,
                          const std::string& promptForMeta,
                          VibeAppManifest& manifestOut) {
  manifestOut = {};
  manifestOut.id = VibeRuntime::sanitizeAppId(mo["id"] | (mo["name"] | "vibe-app"));
  manifestOut.name = mo["name"] | manifestOut.id.c_str();
  manifestOut.subtitle = mo["subtitle"] | "Vibe-coded Clara app";
  manifestOut.description = mo["description"] | "";
  manifestOut.prompt = promptForMeta;
  manifestOut.author = "Gemini Vibe Studio";
  manifestOut.version = "1.0";
  int rsec = mo["refreshSec"] | 0;
  manifestOut.refreshSec = (rsec <= 0) ? 0 : std::max(10, rsec);
  if (mo["fields"].is<JsonArrayConst>()) {
    for (JsonObjectConst fo : mo["fields"].as<JsonArrayConst>()) {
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
      manifestOut.fields.push_back(std::move(f));
    }
  }
}

bool parseVibePayload(const std::string& rawReply,
                      const std::string& promptForMeta,
                      VibeAppManifest& manifestOut,
                      std::string& luaOut,
                      std::string& errOut) {
  // Primary format: unescaped ===MANIFEST_JSON=== / ===LUA_CODE=== / ===END===
  constexpr const char* kManTag = "===MANIFEST_JSON===";
  constexpr const char* kLuaTag = "===LUA_CODE===";
  constexpr const char* kEndTag = "===END===";
  size_t mPos = rawReply.find(kManTag);
  size_t lPos = rawReply.find(kLuaTag);
  if (mPos != std::string::npos && lPos != std::string::npos && lPos > mPos) {
    std::string manRaw = rawReply.substr(mPos + std::strlen(kManTag), lPos - (mPos + std::strlen(kManTag)));
    std::string luaRaw = rawReply.substr(lPos + std::strlen(kLuaTag));
    size_t ePos = luaRaw.find(kEndTag);
    if (ePos != std::string::npos) luaRaw = luaRaw.substr(0, ePos);

    std::string manJson = stripCodeFencesAndExtractJson(manRaw);
    JsonDocument doc;
    DeserializationError derr = deserializeJson(doc, manJson);
    if (derr != DeserializationError::Ok || !doc.is<JsonObjectConst>()) {
      errOut = std::string("Invalid manifest JSON: ") + derr.c_str();
      return false;
    }
    fillManifestFromJson(doc.as<JsonObjectConst>(), promptForMeta, manifestOut);
    luaOut = trimAndStripFences(luaRaw);
    if (luaOut.size() < 20) {
      errOut = "Generated Lua script is empty";
      return false;
    }
    return true;
  }

  // Fallback format: single JSON object {"manifest": {...}, "lua": "..."}
  std::string jsonText = stripCodeFencesAndExtractJson(rawReply);
  JsonDocument doc;
  DeserializationError derr = deserializeJson(doc, jsonText);
  if (derr != DeserializationError::Ok) {
    errOut = std::string("Invalid JSON from Gemini: ") + derr.c_str();
    return false;
  }
  if (!doc["lua"].is<const char*>() || !doc["manifest"].is<JsonObjectConst>()) {
    errOut = "Output missing manifest/lua sections";
    return false;
  }
  luaOut = doc["lua"].as<const char*>();
  if (luaOut.size() < 20) {
    errOut = "Generated Lua script is empty";
    return false;
  }
  fillManifestFromJson(doc["manifest"].as<JsonObjectConst>(), promptForMeta, manifestOut);
  return true;
}

VibeGenerateResult runGenerateWithRepair(AiEngine& ai,
                                         FontEngine& fonts,
                                         const std::string& dataDir,
                                         const std::string& userPrompt,
                                         const std::string& metaPrompt,
                                         const std::string& forcedId,
                                         bool enableSearch) {
  VibeGenerateResult res;
  std::string reply, err;
  std::fprintf(stderr, "[VIBE] Calling Gemini (search=%d, max_tokens=65536, thinking=xhigh)\n",
               enableSearch ? 1 : 0);
  if (!ai.callGeminiRaw(kVibeSystemPrompt, userPrompt, reply, err, enableSearch, 65536, "xhigh")) {
    res.error = err.empty() ? "Gemini request failed" : err;
    std::fprintf(stderr, "[VIBE] Gemini call failed: %s\n", res.error.c_str());
    return res;
  }
  std::fprintf(stderr, "[VIBE] Received %zu bytes from Gemini\n", reply.size());

  VibeAppManifest manifest;
  std::string luaCode;
  std::string parseErr;
  bool parsed = parseVibePayload(reply, metaPrompt, manifest, luaCode, parseErr);
  if (parsed && !forcedId.empty()) manifest.id = VibeRuntime::sanitizeAppId(forcedId);

  Canvas scratch;
  std::string runErr;
  bool valid = false;
  if (parsed) {
    auto cfg = VibeRuntime::loadConfig(dataDir, manifest.id);
    valid = VibeRuntime::dryRunScript(luaCode, manifest, cfg, scratch, fonts, runErr);
  } else {
    runErr = parseErr;
  }

  // Auto-heal loop: up to 2 repair attempts feeding exact error back to Gemini
  for (int attempt = 1; !valid && attempt <= 2; ++attempt) {
    std::fprintf(stderr, "[VIBE] Validation failed (attempt %d): %s\n", attempt, runErr.c_str());
    res.repairAttempts = attempt;
    std::ostringstream fixPrompt;
    fixPrompt << "Your previous Clara Vibe Studio output failed validation.\n"
              << "Error: " << runErr << "\n\n"
              << "Fix the issue and return ONLY the exact two sections:\n"
              << "===MANIFEST_JSON===\n{ ... }\n===LUA_CODE===\n-- fixed Lua 5.4 code\n===END===\n\n"
              << "Previous output:\n" << (reply.size() > 14000 ? reply.substr(0, 14000) : reply);
    std::string fixReply, fixNetErr;
    if (!ai.callGeminiRaw(kVibeSystemPrompt, fixPrompt.str(), fixReply, fixNetErr, false, 65536, "xhigh")) {
      res.error = "Repair failed: " + fixNetErr;
      std::fprintf(stderr, "[VIBE] %s\n", res.error.c_str());
      return res;
    }
    reply = fixReply;
    parsed = parseVibePayload(reply, metaPrompt, manifest, luaCode, parseErr);
    if (parsed && !forcedId.empty()) manifest.id = VibeRuntime::sanitizeAppId(forcedId);
    if (parsed) {
      auto cfg = VibeRuntime::loadConfig(dataDir, manifest.id);
      valid = VibeRuntime::dryRunScript(luaCode, manifest, cfg, scratch, fonts, runErr);
    } else {
      runErr = parseErr;
    }
  }

  if (!valid) {
    res.error = "Validation failed: " + runErr;
    std::fprintf(stderr, "[VIBE] %s\n", res.error.c_str());
    return res;
  }

  if (!VibeRuntime::saveAppBundle(dataDir, manifest, luaCode)) {
    res.error = "Failed to save app bundle to disk";
    std::fprintf(stderr, "[VIBE] %s\n", res.error.c_str());
    return res;
  }

  auto cfg = VibeRuntime::loadConfig(dataDir, manifest.id);
  auto sec = VibeRuntime::loadSecrets(dataDir, manifest.id);
  res.ok = true;
  res.appId = manifest.id;
  res.appName = manifest.name;
  res.needsSetup = VibeRuntime::hasMissingRequiredFields(manifest, cfg, sec);
  std::fprintf(stderr, "[VIBE] Saved app '%s' (%s) needsSetup=%d repairs=%d\n",
               res.appName.c_str(), res.appId.c_str(), res.needsSetup ? 1 : 0, res.repairAttempts);
  return res;
}

}  // namespace

VibeGenerateResult VibeStudio::generateApp(AiEngine& ai,
                                           FontEngine& fonts,
                                           const std::string& dataDir,
                                           const std::string& userPrompt) {
  std::ostringstream p;
  p << "Design and build a stunning, ultra-clean E-Ink Clara app for this request:\n"
    << userPrompt << "\n\n"
    << "Remember: put Swiss/Braun E-Ink design craft at the forefront, use keyless public APIs whenever available, "
    << "and declare any needed address/settings/API keys in manifest.fields.";
  return runGenerateWithRepair(ai, fonts, dataDir, p.str(), userPrompt, "", true);
}

VibeGenerateResult VibeStudio::refineApp(AiEngine& ai,
                                         FontEngine& fonts,
                                         const std::string& dataDir,
                                         const std::string& appId,
                                         const std::string& instruction) {
  VibeGenerateResult res;
  VibeAppManifest existing;
  if (!VibeRuntime::loadManifest(dataDir, appId, existing)) {
    res.error = "App not found: " + appId;
    return res;
  }
  std::string luaCode;
  if (!VibeRuntime::loadLuaSource(dataDir, appId, luaCode)) {
    res.error = "App source missing: " + appId;
    return res;
  }

  // Never include secrets.json in prompts sent to Gemini!
  JsonDocument curMeta;
  curMeta["id"] = existing.id;
  curMeta["name"] = existing.name;
  curMeta["subtitle"] = existing.subtitle;
  curMeta["description"] = existing.description;
  curMeta["refreshSec"] = existing.refreshSec;
  JsonArray fArr = curMeta["fields"].to<JsonArray>();
  for (const auto& f : existing.fields) {
    JsonObject fo = fArr.add<JsonObject>();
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
  std::string curMetaStr;
  serializeJsonPretty(curMeta, curMetaStr);

  std::ostringstream p;
  p << "Refine this existing Clara Vibe Studio app while preserving its id (\"" << existing.id
    << "\") and elevating its Swiss E-Ink visual craft.\n\n"
    << "Refinement request:\n" << instruction << "\n\n"
    << "Current manifest.json:\n" << curMetaStr << "\n\n"
    << "Current app.lua:\n" << luaCode << "\n";

  return runGenerateWithRepair(ai, fonts, dataDir, p.str(),
                               existing.prompt.empty() ? instruction : existing.prompt,
                               existing.id, true);
}

}  // namespace clara
