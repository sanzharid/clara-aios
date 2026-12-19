#pragma once

#include "vibe/VibeRuntime.h"

#include <filesystem>
#include <string>

namespace clara {

namespace builtin_vibe {

inline const char* kFlightRadarLua = R"LUA(
-- SkyWatch Radar — Live ADS-B Flight Tracker for Clara AIOS
-- Keyless primary: opendata.adsb.fi | Fallback: opensky-network.org

state = {
  planes = {},
  mode = "demo",   -- "live" | "demo" | "error"
  status = "Tap Setup to enter your home address",
  last_sync = "--:--",
  home_label = "Sample Airspace",
  selected_idx = nil,
  radius_km = 30,
  units = "aviation", -- "aviation" (ft/kt) | "metric" (m/kmh)
  source = "demo",
}

local function load_demo_planes()
  state.planes = {
    { callsign="KLM1009", reg="PH-BXA", type="B738", desc="Boeing 737-800", alt_ft=8225, gs_kt=302, track=26,  baro_rate=-1472, squawk="1000", dist_km=4.8,  bearing=32  },
    { callsign="TRA2M",   reg="PH-HZW", type="B738", desc="Boeing 737-800", alt_ft=3150, gs_kt=184, track=184, baro_rate=-768,  squawk="1000", dist_km=8.6,  bearing=215 },
    { callsign="RYR845W", reg="EI-ENJ", type="B738", desc="Boeing 737-800", alt_ft=38000, gs_kt=425, track=245, baro_rate=0,    squawk="3521", dist_km=14.2, bearing=112 },
    { callsign="DLH9YT",  reg="D-AIUC", type="A320", desc="Airbus A320",    alt_ft=11400, gs_kt=348, track=132, baro_rate=1280, squawk="2246", dist_km=18.9, bearing=295 },
    { callsign="BCS2215", reg="OE-LNQ", type="B752", desc="Boeing 757-200", alt_ft=37000, gs_kt=473, track=96,  baro_rate=0,    squawk="2267", dist_km=23.5, bearing=348 },
    { callsign="BOX193",  reg="D-AALO", type="B77L", desc="Boeing 777F",    alt_ft=39000, gs_kt=466, track=95,  baro_rate=64,   squawk="2007", dist_km=27.1, bearing=168 },
  }
  state.mode = "demo"
  state.source = "sample"
  state.home_label = "Sample Airspace"
  state.status = "Demo preview — tap Setup for live flights over your home"
  state.last_sync = clara.time_str()
end

function init()
  local r = tonumber(clara.config_get("radius_km", "30"))
  if r and r >= 10 then state.radius_km = math.floor(r) end
  state.units = clara.config_get("units", "aviation")
  local addr = clara.config_get("home_address", "")
  if addr == "" then
    load_demo_planes()
  else
    state.home_label = clara.config_get("_geo_label", addr)
    state.status = "Ready — tap Refresh to scan sky"
  end
end

local function trim(s)
  if type(s) ~= "string" then return "" end
  return (s:gsub("^%s+", ""):gsub("%s+$", ""))
end

local function cardinal(deg)
  local dirs = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"}
  local i = math.floor(((deg or 0) + 22.5) / 45.0) % 8 + 1
  return dirs[i]
end

local function fmt_alt(ft)
  if not ft or ft <= 0 then return "GND" end
  if state.units == "metric" then
    local m = math.floor(ft * 0.3048 + 0.5)
    return string.format("%d m", m)
  end
  return string.format("%d ft", math.floor(ft + 0.5))
end

local function fmt_spd(kt)
  if not kt then return "--" end
  if state.units == "metric" then
    return string.format("%d km/h", math.floor(kt * 1.852 + 0.5))
  end
  return string.format("%d kt", math.floor(kt + 0.5))
end

local function trend_sym(rate)
  if not rate then return "=" end
  if rate > 250 then return "CLB" end
  if rate < -250 then return "DES" end
  return "LVL"
end

local function sort_planes(list)
  table.sort(list, function(a, b)
    return (a.dist_km or 9999) < (b.dist_km or 9999)
  end)
end

local function fetch_adsb_fi(lat, lon, radius_km)
  local nm = math.max(5, math.floor(radius_km / 1.852 + 0.5))
  local url = string.format("https://opendata.adsb.fi/api/v2/lat/%.5f/lon/%.5f/dist/%d", lat, lon, nm)
  local ok, status, body = clara.http_get(url, 18)
  if not ok or status < 200 or status >= 300 or #body < 10 then
    return nil, "adsb.fi HTTP " .. tostring(status)
  end
  local data, err = clara.json_decode(body)
  if not data or type(data.aircraft) ~= "table" then
    return nil, "adsb.fi parse error: " .. tostring(err)
  end
  local list = {}
  for _, ac in ipairs(data.aircraft) do
    local alt = ac.alt_baro
    local ac_type = ac.t or ""
    if type(ac.lat) == "number" and type(ac.lon) == "number" and alt ~= "ground" and ac_type ~= "GND" then
      local dist, brng = clara.haversine_km(lat, lon, ac.lat, ac.lon)
      if dist <= radius_km * 1.08 then
        local cs = trim(ac.flight or "")
        if cs == "" then cs = trim(ac.r or ac.hex or "N/A") end
        local alt_ft = (type(alt) == "number") and alt or 0
        list[#list + 1] = {
          callsign = cs,
          reg = trim(ac.r or ""),
          type = ac_type ~= "" and ac_type or "ACFT",
          desc = trim(ac.desc or ac_type),
          alt_ft = alt_ft,
          gs_kt = (type(ac.gs) == "number") and ac.gs or 0,
          track = (type(ac.track) == "number") and ac.track or ((type(ac.true_heading) == "number") and ac.true_heading or 0),
          baro_rate = (type(ac.baro_rate) == "number") and ac.baro_rate or 0,
          squawk = tostring(ac.squawk or "----"),
          dist_km = dist,
          bearing = brng,
        }
      end
    end
  end
  return list, nil
end

local function fetch_opensky(lat, lon, radius_km)
  local dlat = radius_km / 111.0
  local coslat = math.max(0.2, math.cos(math.rad(lat)))
  local dlon = radius_km / (111.0 * coslat)
  local url = string.format(
    "https://opensky-network.org/api/states/all?lamin=%.4f&lomin=%.4f&lamax=%.4f&lomax=%.4f",
    lat - dlat, lon - dlon, lat + dlat, lon + dlon
  )
  local ok, status, body = clara.http_get(url, 18)
  if not ok or status < 200 or status >= 300 or #body < 10 then
    return nil, "OpenSky HTTP " .. tostring(status)
  end
  local data = clara.json_decode(body)
  if not data or type(data.states) ~= "table" then
    return nil, "OpenSky parse error"
  end
  local list = {}
  for _, st in ipairs(data.states) do
    local s_lon, s_lat = st[6], st[7]
    local on_ground = st[9]
    if type(s_lat) == "number" and type(s_lon) == "number" and not on_ground then
      local dist, brng = clara.haversine_km(lat, lon, s_lat, s_lon)
      if dist <= radius_km * 1.08 then
        local cs = trim(st[2] or st[1] or "N/A")
        local alt_m = (type(st[8]) == "number") and st[8] or 0
        local spd_ms = (type(st[10]) == "number") and st[10] or 0
        local vrate_ms = (type(st[12]) == "number") and st[12] or 0
        list[#list + 1] = {
          callsign = cs,
          reg = "",
          type = "ADS-B",
          desc = trim(st[3] or "Aircraft"),
          alt_ft = alt_m * 3.28084,
          gs_kt = spd_ms * 1.94384,
          track = (type(st[11]) == "number") and st[11] or 0,
          baro_rate = vrate_ms * 196.85,
          squawk = tostring(st[15] or "----"),
          dist_km = dist,
          bearing = brng,
        }
      end
    end
  end
  return list, nil
end

function fetch()
  local addr = trim(clara.config_get("home_address", ""))
  local r = tonumber(clara.config_get("radius_km", "30"))
  if r and r >= 10 then state.radius_km = math.floor(r) end
  state.units = clara.config_get("units", "aviation")

  if addr == "" then
    load_demo_planes()
    return
  end

  local ok_geo, lat, lon, label = clara.geocode(addr)
  if not ok_geo then
    state.mode = "error"
    state.status = "Could not geocode address — check Wi-Fi or Setup"
    return
  end
  state.home_label = label or addr

  local list, err1 = fetch_adsb_fi(lat, lon, state.radius_km)
  if list then
    sort_planes(list)
    state.planes = list
    state.mode = "live"
    state.source = "adsb.fi"
    state.status = string.format("%d airborne within %d km", #list, state.radius_km)
    state.last_sync = clara.time_str()
    return
  end

  local list2, err2 = fetch_opensky(lat, lon, state.radius_km)
  if list2 then
    sort_planes(list2)
    state.planes = list2
    state.mode = "live"
    state.source = "opensky"
    state.status = string.format("%d airborne within %d km", #list2, state.radius_km)
    state.last_sync = clara.time_str()
    return
  end

  state.mode = "error"
  state.status = "Feed error (" .. tostring(err1) .. " / " .. tostring(err2) .. ")"
end

function render()
  clara.clear(clara.WHITE)

  local pad = 28
  local topY = 98

  -- Top Hero Row: Left Location/Status Card | Right Closest Plane Overhead Card
  local leftW = 492
  local rightW = clara.W - pad * 2 - leftW - 18
  local heroH = 126

  clara.card(pad, topY, leftW, heroH, { fill = clara.SURFACE, border = clara.BORDER, borderW = 2, radius = 18 })
  local modeLabel = (state.mode == "live") and "LIVE" or ((state.mode == "error") and "RETRY" or "DEMO")
  local bw = clara.badge(pad + 18, topY + 16, modeLabel, state.mode == "live", 14)
  clara.text(pad + 18 + bw + 12, topY + 19, state.source .. " · " .. state.last_sync, 17, "regular", clara.MUTED, "left", leftW - bw - 56)
  clara.text(pad + 18, topY + 52, state.home_label, 27, "bold", clara.BLACK, "left", leftW - 36)
  clara.text(pad + 18, topY + 89, string.format("%d airborne  ·  %d km radius", #state.planes, state.radius_km), 19, "regular", clara.INK, "left", leftW - 36)

  local rx = pad + leftW + 18
  local closest = state.planes[1]
  if closest then
    clara.card(rx, topY, rightW, heroH, { fill = clara.BLACK, border = clara.BLACK, borderW = 2, radius = 18, hitId = "plane:1" })
    clara.text(rx + 20, topY + 14, "CLOSEST OVERHEAD", 14, "bold", clara.BORDER, "left", rightW - 40)
    clara.text(rx + 20, topY + 38, closest.callsign, 32, "bold", clara.WHITE, "left", rightW - 160)
    clara.text(rx + rightW - 160, topY + 42, string.format("%.1f km", closest.dist_km), 24, "bold", clara.WHITE, "right", 140)
    local sub = string.format("%s · %s · %s · %s", closest.type, fmt_alt(closest.alt_ft), trend_sym(closest.baro_rate), cardinal(closest.bearing))
    clara.text(rx + 20, topY + 86, sub, 18, "regular", clara.SURFACE, "left", rightW - 40)
  else
    clara.card(rx, topY, rightW, heroH, { fill = clara.SURFACE, border = clara.BORDER, borderW = 2, radius = 18 })
    clara.text(rx + 20, topY + 26, "CLEAR SKIES", 20, "bold", clara.MUTED, "center", rightW - 40)
    clara.text(rx + 20, topY + 62, "No aircraft detected in range", 20, "regular", clara.INK, "center", rightW - 40)
  end

  -- Center Polar Radar Scope
  local rCx = clara.W / 2
  local rCy = 528
  local rRad = 272
  local ring1 = tostring(math.floor(state.radius_km / 3 + 0.5)) .. "k"
  local ring2 = tostring(math.floor(state.radius_km * 2 / 3 + 0.5)) .. "k"
  local ring3 = tostring(state.radius_km) .. "k"
  clara.radar_scope(rCx, rCy, rRad, { ring1, ring2, ring3 })

  -- Plot aircraft inside scope
  local plottedLabels = {}
  local maxPlot = math.min(#state.planes, 16)
  for i = maxPlot, 1, -1 do
    local p = state.planes[i]
    local frac = math.min(0.96, (p.dist_km or 0) / math.max(1, state.radius_km))
    local br = math.rad(p.bearing or 0)
    local px = math.floor(rCx + math.sin(br) * frac * rRad + 0.5)
    local py = math.floor(rCy - math.cos(br) * frac * rRad + 0.5)
    local sel = (state.selected_idx == i)
    clara.aircraft_icon(px, py, sel and 36 or 28, p.track or 0, true, sel)
    clara.hit("plane:" .. tostring(i), px - 34, py - 34, 68, 68)

    if i <= 8 or sel then
      local lx = px + 20
      local ly = py - 24
      local align = "left"
      if px > rCx + rRad * 0.40 then
        lx = px - 114
        align = "right"
      end
      local collides = false
      for _, prev in ipairs(plottedLabels) do
        if math.abs(prev.x - lx) < 88 and math.abs(prev.y - ly) < 24 then
          collides = true
          break
        end
      end
      if not collides or sel then
        plottedLabels[#plottedLabels + 1] = { x = lx, y = ly }
        clara.rect(lx - 4, ly - 2, 102, 24, clara.WHITE, true, 4, 0)
        clara.text(lx, ly, p.callsign, sel and 17 or 14, "bold", clara.BLACK, align, 94)
      end
    end
  end

  -- Segmented Range & Action Strip
  local stripY = 834
  local ranges = { 15, 30, 60, 100 }
  local rw = 148
  local gx = pad
  for _, rv in ipairs(ranges) do
    clara.pill(gx, stripY, rw, 60, tostring(rv) .. " km", state.radius_km == rv, "range:" .. tostring(rv), 20)
    gx = gx + rw + 12
  end
  local unitLbl = (state.units == "metric") and "m / km/h" or "ft / kt"
  clara.button("toggle:units", gx + 8, stripY, 178, 60, unitLbl, false, 19, 14)
  clara.button("open:setup", clara.W - pad - 186, stripY, 186, 60, "Home Addr", false, 19, 14)

  -- Bottom Telemetry Drawer: List OR Selected Flight Inspector
  local dy = 916
  local dw = clara.W - pad * 2
  local dh = 374

  if state.selected_idx and state.planes[state.selected_idx] then
    local p = state.planes[state.selected_idx]
    clara.card(pad, dy, dw, dh, { fill = clara.WHITE, border = clara.BLACK, borderW = 3, radius = 22 })
    clara.text(pad + 28, dy + 22, p.callsign, 40, "bold", clara.BLACK, "left", 360)
    clara.badge(pad + 28, dy + 74, p.type ~= "" and p.type or "ACFT", true, 16)
    clara.text(pad + 132, dy + 77, p.reg ~= "" and p.reg or "Unregistered", 21, "regular", clara.MUTED, "left", 300)
    clara.button("plane:back", pad + dw - 214, dy + 24, 186, 64, "All Flights", false, 20, 14)

    clara.text(pad + 28, dy + 114, p.desc ~= "" and p.desc or "Live ADS-B Aircraft", 24, "serif", clara.INK, "left", dw - 56)
    clara.divider(pad + 28, dy + 154, dw - 56, clara.BORDER, 2)

    local kw = (dw - 84) / 3
    clara.kpi(pad + 28, dy + 172, kw, 112, "ALTITUDE", fmt_alt(p.alt_ft), string.format("V/S %+d fpm (%s)", math.floor(p.baro_rate or 0), trend_sym(p.baro_rate)), false)
    clara.kpi(pad + 42 + kw, dy + 172, kw, 112, "GROUND SPEED", fmt_spd(p.gs_kt), string.format("Track %03d deg", math.floor((p.track or 0) + 0.5)), false)
    clara.kpi(pad + 56 + kw * 2, dy + 172, kw, 112, "DISTANCE", string.format("%.1f km", p.dist_km), string.format("%s (%03d deg)", cardinal(p.bearing), math.floor((p.bearing or 0) + 0.5)), true)

    clara.text(pad + 28, dy + 312, "Squawk: " .. tostring(p.squawk or "----") .. "   ·   Source: " .. state.source .. "   ·   Updated " .. state.last_sync, 18, "regular", clara.MUTED, "left", 620)
    clara.text(pad + dw - 328, dy + 312, "Tap radar dot to inspect", 17, "italic", clara.MUTED, "right", 300)
  else
    clara.text(pad + 4, dy + 2, "CLOSEST OVERHEAD AIRCRAFT", 17, "bold", clara.MUTED, "left", 420)
    clara.text(pad + dw - 564, dy + 2, state.status, 15, "regular", clara.MUTED, "right", 560)

    local ry = dy + 32
    local rowH = 80
    local showN = math.min(4, #state.planes)
    if showN == 0 then
      clara.card(pad, ry, dw, 160, { fill = clara.SURFACE, border = clara.BORDER, borderW = 2, radius = 18 })
      clara.text(pad + 24, ry + 56, "No airborne planes inside " .. tostring(state.radius_km) .. " km. Try a wider range.", 23, "regular", clara.INK, "center", dw - 48)
    else
      for i = 1, showN do
        local p = state.planes[i]
        clara.card(pad, ry, dw, rowH - 8, { fill = (i == 1) and clara.SURFACE or clara.WHITE, border = (i == 1) and clara.BLACK or clara.BORDER, borderW = 2, radius = 14, hitId = "plane:" .. tostring(i) })
        clara.aircraft_icon(pad + 38, ry + 36, 26, p.track or 0, true, false)
        clara.text(pad + 72, ry + 11, p.callsign, 25, "bold", clara.BLACK, "left", 220)
        local modelStr = (p.desc ~= "" and p.desc or p.type)
        clara.text(pad + 72, ry + 42, modelStr, 17, "regular", clara.MUTED, "left", 360)
        clara.text(pad + 430, ry + 21, fmt_alt(p.alt_ft) .. " " .. trend_sym(p.baro_rate), 19, "bold", clara.INK, "left", 190)
        clara.text(pad + 640, ry + 21, fmt_spd(p.gs_kt), 19, "regular", clara.INK, "left", 140)
        clara.text(pad + dw - 214, ry + 19, string.format("%.1f km %s", p.dist_km, cardinal(p.bearing)), 21, "bold", clara.BLACK, "right", 190)
        ry = ry + rowH
      end
    end
  end
end

function on_tap(id, x, y)
  if id:sub(1, 6) == "range:" then
    local val = id:sub(7)
    state.radius_km = tonumber(val) or 30
    clara.config_set("radius_km", tostring(state.radius_km))
    state.selected_idx = nil
    clara.toast("Range: " .. tostring(state.radius_km) .. " km")
    if state.mode ~= "demo" then
      clara.request_fetch()
    end
    return
  end
  if id == "toggle:units" then
    state.units = (state.units == "metric") and "aviation" or "metric"
    clara.config_set("units", state.units)
    clara.toast(state.units == "metric" and "Units: m / km/h" or "Units: ft / kt")
    return
  end
  if id == "open:setup" then
    clara.request_setup()
    return
  end
  if id == "plane:back" then
    state.selected_idx = nil
    return
  end
  if id:sub(1, 6) == "plane:" then
    local idx = tonumber(id:sub(7))
    if idx and state.planes[idx] then
      state.selected_idx = (state.selected_idx == idx) and nil or idx
    end
  end
end
)LUA";

inline void ensureBuiltinVibeApps(const std::string& dataDir) {
  namespace fs = std::filesystem;
  fs::path manifestPath = fs::path(VibeRuntime::appDir(dataDir, "flight-radar")) / "manifest.json";
  std::error_code ec;
  if (fs::exists(manifestPath, ec)) {
    return;  // Preserve user refinements & settings
  }
  VibeAppManifest m;
  m.id = "flight-radar";
  m.name = "SkyWatch Radar";
  m.subtitle = "Live planes flying over your house";
  m.description = "Polar ADS-B aviation radar using keyless opendata.adsb.fi (with OpenSky fallback) and automatic address geocoding.";
  m.prompt = "Create a live flight radar tracker showing which planes are flying over my house.";
  m.author = "Clara Built-in";
  m.version = "1.0";
  m.refreshSec = 20;

  VibeField fAddr;
  fAddr.key = "home_address";
  fAddr.label = "Home Address or City";
  fAddr.type = "text";
  fAddr.defaultVal = "";
  fAddr.placeholder = "e.g. Amsterdam, Netherlands";
  fAddr.required = true;
  m.fields.push_back(fAddr);

  VibeField fRad;
  fRad.key = "radius_km";
  fRad.label = "Radar Range (km)";
  fRad.type = "choice";
  fRad.defaultVal = "30";
  fRad.options = {"15", "30", "60", "100"};
  m.fields.push_back(fRad);

  VibeField fUnits;
  fUnits.key = "units";
  fUnits.label = "Measurement Units";
  fUnits.type = "choice";
  fUnits.defaultVal = "aviation";
  fUnits.options = {"aviation", "metric"};
  m.fields.push_back(fUnits);

  VibeField fKey;
  fKey.key = "adsb_api_key";
  fKey.label = "Custom ADS-B Key (Optional)";
  fKey.type = "secret";
  fKey.defaultVal = "";
  fKey.placeholder = "Leave blank for free opendata.adsb.fi";
  m.fields.push_back(fKey);

  VibeRuntime::saveAppBundle(dataDir, m, kFlightRadarLua);
}

}  // namespace builtin_vibe

}  // namespace clara
