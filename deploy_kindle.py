#!/usr/bin/env python3
"""Deploy Clara AIOS to a mounted jailbroken Kindle Paperwhite 3 (leaving KUAL/KOReader/books untouched)."""

import base64
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import sys
import zlib

ROOT = Path(__file__).resolve().parent
CROSSMUX_TOOLS = Path(os.environ.get("CROSSMUX_ROOT", str(ROOT.parent / "crossmux-kobo"))) / "tools"

CLARA_KINDLE_SH = """#!/bin/sh

SCRIPT_DIR="$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd -P)"
if [ "${SCRIPT_DIR}" != "/var/tmp" ]; then
    cp -pf "/mnt/us/clara/clara.sh" /var/tmp/clara.sh
    cp -pf "/mnt/us/clara/clara-aios" /var/tmp/clara-aios
    [ -f "/mnt/us/clara/curl" ] && cp -pf "/mnt/us/clara/curl" /var/tmp/curl && chmod 755 /var/tmp/curl
    chmod 755 /var/tmp/clara.sh /var/tmp/clara-aios
    exec /var/tmp/clara.sh "$@"
fi

FROM_KUAL="no"
STOP_FRAMEWORK="no"
while [ $# -gt 0 ]; do
    case "$1" in
        --kual) FROM_KUAL="yes" ;;
        --framework_stop) STOP_FRAMEWORK="yes" ;;
    esac
    shift
done

if [ "${FROM_KUAL}" = "yes" ]; then
    if [ "$(nice 2>/dev/null)" = "5" ]; then
        renice -n -5 $$ >/dev/null 2>&1 || true
    fi
    usleep 250000 2>/dev/null || sleep 1
fi

AWESOME_STOPPED="no"
VOLUMD_STOPPED="no"
PILLOW_DISABLED="no"
IPTABLES_ADDED="no"
CLEANED_UP="0"

cleanup() {
    if [ "${CLEANED_UP}" -ne 0 ]; then
        return
    fi
    CLEANED_UP="1"
    sync

    lipc-set-prop -i com.lab126.powerd preventScreenSaver 0 >/dev/null 2>&1 || true

    if [ "${IPTABLES_ADDED}" = "yes" ]; then
        iptables -D INPUT -i wlan0 -p tcp --dport 8080 -j ACCEPT >/dev/null 2>&1 || true
    fi

    if [ "${VOLUMD_STOPPED}" = "yes" ]; then
        killall -CONT volumd >/dev/null 2>&1 || true
    fi

    if [ "${STOP_FRAMEWORK}" = "yes" ]; then
        cd / && start lab126_gui >/dev/null 2>&1 || true
    else
        if [ "${AWESOME_STOPPED}" = "yes" ]; then
            killall -CONT awesome >/dev/null 2>&1 || true
        fi
        if [ -f /var/tmp/clara-fb.dump ]; then
            cat /var/tmp/clara-fb.dump >/dev/fb0 2>/dev/null || true
            rm -f /var/tmp/clara-fb.dump
        fi
        if [ "${PILLOW_DISABLED}" = "yes" ]; then
            lipc-set-prop com.lab126.pillow disableEnablePillow enable >/dev/null 2>&1 || true
            lipc-set-prop com.lab126.appmgrd start app://com.lab126.booklet.home >/dev/null 2>&1 || true
        fi
    fi

    rm -f /var/tmp/clara-aios /var/tmp/clara.sh /var/tmp/clara-fb.dump /var/tmp/curl
}

trap 'cleanup; exit 130' INT
trap 'cleanup; exit 143' TERM

if iptables -A INPUT -i wlan0 -p tcp --dport 8080 -j ACCEPT >/dev/null 2>&1; then
    IPTABLES_ADDED="yes"
fi

cat /dev/fb0 >/var/tmp/clara-fb.dump 2>/dev/null || true
lipc-set-prop -i com.lab126.powerd preventScreenSaver 1 >/dev/null 2>&1 || true

if [ "${STOP_FRAMEWORK}" = "yes" ]; then
    trap "" TERM
    stop lab126_gui >/dev/null 2>&1 || true
    usleep 1250000 2>/dev/null || sleep 2
    trap 'cleanup; exit 143' TERM
else
    lipc-set-prop com.lab126.pillow disableEnablePillow disable >/dev/null 2>&1 && PILLOW_DISABLED="yes" || true
    if killall -STOP awesome >/dev/null 2>&1; then
        AWESOME_STOPPED="yes"
    fi
fi

if killall -STOP volumd >/dev/null 2>&1; then
    VOLUMD_STOPPED="yes"
fi

export PATH="/var/tmp:${PATH}"
export CURL_CA_BUNDLE=/mnt/us/clara/cacert.pem
export CLARA_FONTS_DIR=/mnt/us/clara/fonts
export CLARA_APP_DIR=/mnt/us/clara
export CLARA_DATA_DIR=/mnt/us/.clara
export CLARA_BOOKS_DIR=/mnt/us
export CLARA_VAULT_DIR=/mnt/us/ClaraVault
export HOME=/mnt/us/clara

mkdir -p /mnt/us/clara /mnt/us/.clara /mnt/us/ClaraVault
cd /mnt/us/clara || cd /var/tmp

if [ -f /mnt/us/clara/clara.log ]; then
    mv -f /mnt/us/clara/clara.log /mnt/us/clara/clara.prev.log
fi

rc=42
while [ "$rc" -eq 42 ]; do
    if [ -f /mnt/us/clara/clara-aios ]; then
        cp -pf /mnt/us/clara/clara-aios /var/tmp/clara-aios
        chmod 755 /var/tmp/clara-aios
    fi
    /var/tmp/clara-aios >/mnt/us/clara/clara.log 2>&1
    rc=$?
done

cleanup
exit "$rc"
"""

KUAL_CONFIG_XML = """<?xml version="1.0" encoding="UTF-8"?>
<extension>
    <information>
        <name>Clara AIOS</name>
        <version>4.4</version>
        <author>Clara AIOS</author>
        <id>ClaraAIOS</id>
    </information>
    <menus>
        <menu type="json" dynamic="true">menu.json</menu>
    </menus>
</extension>
"""

KUAL_MENU_JSON = """{
    "items": [
        {
            "name": "Clara AIOS",
            "priority": 0,
            "items": [
                {
                    "name": "Start Clara AIOS",
                    "priority": 1,
                    "action": "/mnt/us/clara/clara.sh",
                    "params": "--kual",
                    "status": false,
                    "internal": "status Start Clara AIOS"
                },
                {
                    "name": "Start Clara AIOS (no framework)",
                    "priority": 2,
                    "action": "/mnt/us/clara/clara.sh",
                    "params": "--kual --framework_stop",
                    "status": false,
                    "internal": "status Stop framework and start Clara AIOS"
                }
            ]
        }
    ]
}
"""


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def generate_icon_png_base64(size: int = 256) -> str:
    """Generate a crisp monochrome E-Ink Clara AIOS sparkle icon as base64 PNG."""
    cx = (size - 1) / 2.0
    cy = (size - 1) / 2.0
    outer_r = size * 0.42
    inner_r = size * 0.36
    corner_r = size * 0.16

    def in_rounded_rect(px: float, py: float, half: float, rad: float) -> bool:
        dx = max(abs(px - cx) - (half - rad), 0.0)
        dy = max(abs(py - cy) - (half - rad), 0.0)
        return (dx * dx + dy * dy) <= rad * rad

    def in_sparkle(px: float, py: float, arm: float, waist: float) -> bool:
        nx = abs(px - cx) / arm
        ny = abs(py - cy) / arm
        # Concave 4-point star (astroid-like curve)
        return (nx ** waist + ny ** waist) <= 1.0

    raw = bytearray()
    for y in range(size):
        raw.append(0)  # PNG filter type 0
        for x in range(size):
            px, py = float(x), float(y)
            in_card = in_rounded_rect(px, py, outer_r, corner_r)
            in_fill = in_rounded_rect(px, py, inner_r, corner_r * 0.85)
            # Crisp dark card with thick border & white 4-point sparkle + small secondary sparkle
            if not in_card:
                val = 255
            elif not in_fill:
                val = 16
            elif in_sparkle(px, py, size * 0.24, 0.56):
                val = 255
            else:
                # Small satellite sparkle in top-right quadrant
                sx = abs(px - (cx + size * 0.18)) / (size * 0.065)
                sy = abs(py - (cy - size * 0.18)) / (size * 0.065)
                if (sx ** 0.65 + sy ** 0.65) <= 1.0:
                    val = 255
                else:
                    val = 16
            raw.append(val)

    def chunk(tag: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", size, size, 8, 0, 0, 0, 0)
    idat = zlib.compress(bytes(raw), level=9)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", b"")
    return base64.b64encode(png).decode("ascii")


def build_scriptlet() -> str:
    icon_b64 = generate_icon_png_base64(256)
    return (
        "#!/bin/sh\n"
        "# Name: Clara AIOS\n"
        "# Author: Clara AIOS\n"
        f"# Icon: data:image/png;base64,{icon_b64}\n"
        "# DontUseFBInk\n"
        "\n"
        "/mnt/us/clara/clara.sh --kual\n"
    )


def main() -> int:
    kindle = Path(sys.argv[1] if len(sys.argv) > 1 else "D:/")
    if not ((kindle / "extensions").is_dir() or (kindle / "system").is_dir()):
        print(f"ERROR: Neither {kindle / 'extensions'} nor {kindle / 'system'} found on {kindle}", file=sys.stderr)
        return 1

    src_bin = ROOT / "build" / "clara-aios-kindle"
    if not src_bin.is_file():
        print(f"ERROR: {src_bin} not found. Run build.py --kindle first.", file=sys.stderr)
        return 1

    src_curl = CROSSMUX_TOOLS / "curl"
    src_cacert = CROSSMUX_TOOLS / "cacert.pem"
    if not src_curl.is_file() or not src_cacert.is_file():
        print(f"ERROR: curl or cacert.pem missing in {CROSSMUX_TOOLS}", file=sys.stderr)
        return 1

    fonts_src_dir = ROOT / "assets" / "fonts"
    font_files = sorted(fonts_src_dir.glob("*.ttf"))
    assert len(font_files) >= 6, f"Expected at least 6 TTF files, found {len(font_files)}"

    app_dir = kindle / "clara"
    fonts_dst_dir = app_dir / "fonts"
    data_dir = kindle / ".clara"
    vault_dir = kindle / "ClaraVault"
    ext_dir = kindle / "extensions" / "clara"
    docs_dir = kindle / "documents"

    for d in (app_dir, fonts_dst_dir, data_dir, vault_dir, ext_dir, docs_dir):
        d.mkdir(parents=True, exist_ok=True)

    dst_bin = app_dir / "clara-aios"
    dst_curl = app_dir / "curl"
    dst_cacert = app_dir / "cacert.pem"
    shutil.copy2(src_bin, dst_bin)
    shutil.copy2(src_curl, dst_curl)
    shutil.copy2(src_cacert, dst_cacert)

    for f in font_files:
        shutil.copy2(f, fonts_dst_dir / f.name)

    clara_sh = app_dir / "clara.sh"
    clara_sh.write_bytes(CLARA_KINDLE_SH.encode("utf-8"))

    kual_xml = ext_dir / "config.xml"
    kual_json = ext_dir / "menu.json"
    kual_xml.write_bytes(KUAL_CONFIG_XML.encode("utf-8"))
    kual_json.write_bytes(KUAL_MENU_JSON.encode("utf-8"))

    scriptlet = docs_dir / "Clara AIOS.sh"
    scriptlet.write_bytes(build_scriptlet().encode("utf-8"))

    # Seed Gemini API key from local emu_data if available (never print key value)
    src_key = ROOT / "emu_data" / "gemini_api_key.txt"
    dst_key = data_dir / "gemini_api_key.txt"
    if src_key.is_file() and not dst_key.is_file():
        shutil.copy2(src_key, dst_key)
        print("Seeded .clara/gemini_api_key.txt from emu_data (value hidden)")

    # Ensure config.json enables Gemini Cloud when a key is present
    if dst_key.is_file():
        cfg_file = data_dir / "config.json"
        if cfg_file.is_file():
            try:
                cfg = json.loads(cfg_file.read_text(encoding="utf-8"))
            except Exception:
                cfg = {}
        else:
            cfg = {}
        changed = False
        if cfg.get("aiMode") != "gemini" or not cfg.get("cloudSyncEnabled"):
            cfg["aiMode"] = "gemini"
            cfg["cloudSyncEnabled"] = True
            changed = True
        if cfg.get("geminiModel") in (None, "", "gemini-4-hydrogen"):
            cfg["geminiModel"] = "gemini-4-helium"
            changed = True
        if changed:
            cfg_file.write_text(json.dumps(cfg, indent=2) + "\n", encoding="utf-8")
            print("Configured Gemini Cloud (gemini-4-helium) in .clara/config.json")

    # Verification assertions
    assert sha256(src_bin) == sha256(dst_bin), "clara-aios hash mismatch"
    assert sha256(src_curl) == sha256(dst_curl), "curl hash mismatch"
    assert sha256(src_cacert) == sha256(dst_cacert), "cacert.pem hash mismatch"
    for f in font_files:
        assert sha256(f) == sha256(fonts_dst_dir / f.name), f"font hash mismatch: {f.name}"

    for script in (clara_sh, kual_xml, kual_json, scriptlet):
        raw = script.read_bytes()
        assert b"\r" not in raw, f"CR byte found in {script}"
        assert raw.endswith(b"\n"), f"Missing trailing LF in {script}"

    # Verify JSON is valid
    parsed_menu = json.loads(kual_json.read_text(encoding="utf-8"))
    assert parsed_menu["items"][0]["name"] == "Clara AIOS"

    print("clara-aios   sha256:", sha256(dst_bin))
    print("curl         sha256:", sha256(dst_curl))
    print("cacert.pem   sha256:", sha256(dst_cacert))
    print("fonts        count :", len(font_files))
    print("clara.sh     bytes :", len(clara_sh.read_bytes()))
    print("config.xml   bytes :", len(kual_xml.read_bytes()))
    print("menu.json    bytes :", len(kual_json.read_bytes()))
    print("Clara AIOS.sh bytes:", len(scriptlet.read_bytes()))
    print("gemini_key   exists:", dst_key.is_file())
    print("KINDLE_DEPLOY_VERIFIED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
