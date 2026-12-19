#!/usr/bin/env python3
"""Deploy Clara AIOS v4.0 to a mounted Kobo Clara 2E drive, replacing CrossMux."""

import hashlib
import os
from pathlib import Path
import shutil
import sys

ROOT = Path(__file__).resolve().parent
CROSSMUX_TOOLS = Path(os.environ.get("CROSSMUX_ROOT", str(ROOT.parent / "crossmux-kobo"))) / "tools"

CLARA_SH = """#!/bin/sh

SCRIPT_DIR="$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd -P)"
if [ "${SCRIPT_DIR}" != "/tmp" ]; then
    cp -pf "${SCRIPT_DIR}/clara.sh" /tmp/clara.sh
    cp -pf "${SCRIPT_DIR}/nickel.sh" /tmp/nickel.sh
    cp -pf "${SCRIPT_DIR}/clara-aios" /tmp/clara-aios
    [ -f "${SCRIPT_DIR}/curl" ] && cp -pf "${SCRIPT_DIR}/curl" /tmp/curl && chmod 755 /tmp/curl
    chmod 755 /tmp/clara.sh /tmp/nickel.sh /tmp/clara-aios
    exec /bin/sh /tmp/clara.sh "$@"
fi

if pkill -0 nickel; then
    if [ -n "$(pidof -s nickel)" ]; then
        export $(grep -s -E -e '^(DBUS_SESSION_BUS_ADDRESS|NICKEL_HOME|WIFI_MODULE|LANG|INTERFACE|TZ|PLATFORM|PRODUCT)=' "/proc/$(pidof -s nickel)/environ")
    fi
    sync
    killall -q -TERM nickel hindenburg sickel fickel strickel fontickel adobehost foxitpdf iink bluealsa bluetoothd fmon QtWebEngineProcess
    kill_timeout=0
    while pkill -0 nickel; do
        if [ ${kill_timeout} -ge 16 ]; then
            break
        fi
        usleep 250000
        kill_timeout=$((kill_timeout + 1))
    done
    rm -f /tmp/nickel-hardware-status /run/kobo/udev/fifo
fi

if [ -n "$(pidof -s udevd)" ]; then
    [ -z "${PRODUCT:-}" ] && export $(grep -s -e '^PRODUCT=' "/proc/$(pidof -s udevd)/environ")
    [ -z "${PLATFORM:-}" ] && export $(grep -s -e '^PLATFORM=' "/proc/$(pidof -s udevd)/environ")
    [ -z "${WIFI_MODULE:-}" ] && export $(grep -s -e '^WIFI_MODULE=' "/proc/$(pidof -s udevd)/environ")
    [ -z "${INTERFACE:-}" ] && export $(grep -s -e '^INTERFACE=' "/proc/$(pidof -s udevd)/environ")
fi
if [ -z "${PRODUCT:-}" ] && [ -x /bin/kobo_config.sh ]; then
    PRODUCT="$(/bin/kobo_config.sh)"
    export PRODUCT
fi
if [ -z "${PLATFORM:-}" ]; then
    if [ -d /drivers/mx6sll-ntx/wifi ]; then
        PLATFORM="mx6sll-ntx"
    elif [ -d /drivers/ntx508/wifi ]; then
        PLATFORM="ntx508"
    else
        PLATFORM="freescale"
    fi
fi
export PLATFORM

export PATH="/tmp:${PATH}"
export CURL_CA_BUNDLE=/mnt/onboard/.adds/clara/cacert.pem
export CLARA_FONTS_DIR=/mnt/onboard/.adds/clara/fonts
export CLARA_APP_DIR=/mnt/onboard/.adds/clara
export CLARA_DATA_DIR=/mnt/onboard/.clara
export CLARA_BOOKS_DIR=/mnt/onboard
export CLARA_VAULT_DIR=/mnt/onboard/ClaraVault
export HOME=/mnt/onboard/.adds/clara
cd /mnt/onboard/.adds/clara || cd /tmp

if [ -f /mnt/onboard/.adds/clara/clara.log ]; then
    mv -f /mnt/onboard/.adds/clara/clara.log /mnt/onboard/.adds/clara/clara.prev.log
fi

/tmp/clara-aios >/mnt/onboard/.adds/clara/clara.log 2>&1
rc=$?

if [ "$rc" -eq 42 ]; then
    sync
    exec /bin/sh /mnt/onboard/.adds/clara/clara.sh
fi

sync
/bin/sh /tmp/nickel.sh
exit $rc
"""

NICKEL_SH = """#!/bin/sh
PATH="/sbin:/bin:/usr/sbin:/usr/bin:/usr/lib:"
export LD_LIBRARY_PATH="/usr/local/Kobo"
export QT_GSTREAMER_PLAYBIN_AUDIOSINK=alsasink
export QT_GSTREAMER_PLAYBIN_AUDIOSINK_DEVICE_PARAMETER=bluealsa:DEV=00:00:00:00:00:00

cd /
unset OLDPWD
unset CLARA_FONTS_DIR CLARA_DATA_DIR CLARA_BOOKS_DIR CLARA_VAULT_DIR

if [ -e /etc/init.d/on-animator.sh ]; then
    (
        usleep 400000
        /etc/init.d/on-animator.sh
    ) &
fi

rm -f /tmp/nickel-hardware-status
mkfifo /tmp/nickel-hardware-status
sync

/usr/local/Kobo/hindenburg &
LIBC_FATAL_STDERR_=1 /usr/local/Kobo/nickel -platform kobo -skipFontLoad &
[ "${PLATFORM:-freescale}" != "freescale" ] && udevadm trigger &

exit 0
"""

NM_CONFIG = (
    "menu_item :main :Clara AIOS :cmd_spawn :quiet :"
    "/bin/sh /mnt/onboard/.adds/clara/clara.sh\n"
)


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main() -> int:
    kobo = Path(sys.argv[1] if len(sys.argv) > 1 else "D:/")
    if not (kobo / ".kobo").is_dir():
        print(f"ERROR: {kobo / '.kobo'} not found", file=sys.stderr)
        return 1

    nm_doc = kobo / ".adds" / "nm" / "doc"
    if not nm_doc.is_file():
        print("NickelMenu .adds/nm/doc missing; copying KoboRoot.tgz...")
        shutil.copy2(CROSSMUX_TOOLS / "KoboRoot.tgz", kobo / ".kobo" / "KoboRoot.tgz")
    else:
        print("NickelMenu already installed (.adds/nm/doc present); skipping KoboRoot.tgz.")

    # Preserve Gemini API key if present in .crosspoint
    clara_data = kobo / ".clara"
    clara_data.mkdir(parents=True, exist_ok=True)
    src_key = kobo / ".crosspoint" / "gemini_api_key.txt"
    dst_key = clara_data / "gemini_api_key.txt"
    if src_key.is_file() and not dst_key.is_file():
        shutil.copy2(src_key, dst_key)
        print("Copied Gemini API key to .clara/gemini_api_key.txt")

    # Enable Gemini Cloud by default when an API key is present and migrate default model
    import json
    cfg_file = clara_data / "config.json"
    if cfg_file.is_file():
        try:
            cfg = json.loads(cfg_file.read_text(encoding="utf-8"))
            changed = False
            if dst_key.is_file() and cfg.get("aiMode") != "gemini":
                cfg["aiMode"] = "gemini"
                cfg["cloudSyncEnabled"] = True
                changed = True
                print("Enabled Gemini Cloud mode in .clara/config.json")
            if cfg.get("geminiModel") in (None, "", "gemini-4-hydrogen"):
                cfg["geminiModel"] = "gemini-4-helium"
                changed = True
                print("Migrated geminiModel to gemini-4-helium in .clara/config.json")
            if changed:
                cfg_file.write_text(json.dumps(cfg, indent=2), encoding="utf-8")
        except Exception:
            pass

    app_dir = kobo / ".adds" / "clara"
    fonts_dst_dir = app_dir / "fonts"
    app_dir.mkdir(parents=True, exist_ok=True)
    fonts_dst_dir.mkdir(parents=True, exist_ok=True)

    src_bin = ROOT / "build" / "clara-aios"
    if not src_bin.is_file():
        print(f"ERROR: {src_bin} not found. Run build.py --kobo first.", file=sys.stderr)
        return 1
    dst_bin = app_dir / "clara-aios"
    shutil.copy2(src_bin, dst_bin)

    src_curl = CROSSMUX_TOOLS / "curl"
    dst_curl = app_dir / "curl"
    shutil.copy2(src_curl, dst_curl)

    src_cacert = CROSSMUX_TOOLS / "cacert.pem"
    dst_cacert = app_dir / "cacert.pem"
    shutil.copy2(src_cacert, dst_cacert)

    fonts_src_dir = ROOT / "assets" / "fonts"
    font_files = sorted(fonts_src_dir.glob("*.ttf"))
    assert len(font_files) >= 6, f"Expected at least 6 TTF files, found {len(font_files)}"
    for f in font_files:
        shutil.copy2(f, fonts_dst_dir / f.name)

    (app_dir / "clara.sh").write_bytes(CLARA_SH.encode("utf-8"))
    (app_dir / "nickel.sh").write_bytes(NICKEL_SH.encode("utf-8"))

    nm_dir = kobo / ".adds" / "nm"
    nm_dir.mkdir(parents=True, exist_ok=True)
    (nm_dir / "clara").write_bytes(NM_CONFIG.encode("utf-8"))

    # Remove CrossMux from device
    old_nm_crossmux = nm_dir / "crossmux"
    if old_nm_crossmux.exists():
        old_nm_crossmux.unlink()
        print("Removed .adds/nm/crossmux")

    old_crossmux_dir = kobo / ".adds" / "crossmux"
    if old_crossmux_dir.exists():
        shutil.rmtree(old_crossmux_dir)
        print("Removed .adds/crossmux/")

    # Verification assertions
    assert sha256(src_bin) == sha256(dst_bin), "clara-aios hash mismatch"
    assert sha256(src_curl) == sha256(dst_curl), "curl hash mismatch"
    assert sha256(src_cacert) == sha256(dst_cacert), "cacert.pem hash mismatch"
    for f in font_files:
        assert sha256(f) == sha256(fonts_dst_dir / f.name), f"font hash mismatch: {f.name}"

    for script in (app_dir / "clara.sh", app_dir / "nickel.sh", nm_dir / "clara"):
        raw = script.read_bytes()
        assert b"\r" not in raw, f"CR byte found in {script}"
        assert raw.endswith(b"\n"), f"Missing trailing LF in {script}"

    assert not old_nm_crossmux.exists(), ".adds/nm/crossmux still exists"
    assert not old_crossmux_dir.exists(), ".adds/crossmux still exists"
    assert (nm_dir / "clara").is_file(), ".adds/nm/clara missing"
    assert dst_bin.is_file(), ".adds/clara/clara-aios missing"

    print("clara-aios   sha256:", sha256(dst_bin))
    print("curl         sha256:", sha256(dst_curl))
    print("cacert.pem   sha256:", sha256(dst_cacert))
    print("fonts        count :", len(font_files))
    print("clara.sh     bytes :", len((app_dir / "clara.sh").read_bytes()))
    print("nickel.sh    bytes :", len((app_dir / "nickel.sh").read_bytes()))
    print("nm/clara     bytes :", len((nm_dir / "clara").read_bytes()))
    print("DEPLOY_VERIFIED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
