#!/usr/bin/env python3
"""Build/pack and optionally push Clara AIOS Over-The-Air (OTA) updates over Wi-Fi."""

import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import urllib.error
import urllib.request
import zipfile

ROOT = Path(__file__).resolve().parent
FONTS_DIR = ROOT / "assets" / "fonts"


def verify_arm_static_elf(data: bytes) -> None:
    if len(data) < 131072:
        raise ValueError(f"Binary too small ({len(data)} bytes)")
    if data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 1:
        raise ValueError("Not a 32-bit little-endian ELF binary")
    e_type, e_machine, _ver, _entry, e_phoff, _shoff, _flags, _ehsz, e_phentsz, e_phnum = struct.unpack_from(
        "<HHIIIIIHHH", data, 16
    )
    if e_machine != 40:
        raise ValueError(f"Expected ARM ELF (e_machine=40), got {e_machine}")
    for i in range(e_phnum):
        p_type = struct.unpack_from("<I", data, e_phoff + i * e_phentsz)[0]
        if p_type == 3:
            raise ValueError("ELF contains PT_INTERP (must be statically linked)")


def build_ota_zip(target: str) -> tuple[Path, bytes, str]:
    sys.path.insert(0, str(ROOT))
    if target == "kindle":
        import deploy_kindle as deploy_mod
        bin_path = ROOT / "build" / "clara-aios-kindle"
        ota_zip_path = ROOT / "build" / "clara-ota-kindle.zip"
        clara_sh_bytes = deploy_mod.CLARA_KINDLE_SH.encode("utf-8")
    else:
        import deploy as deploy_mod
        bin_path = ROOT / "build" / "clara-aios"
        ota_zip_path = ROOT / "build" / "clara-ota.zip"
        clara_sh_bytes = deploy_mod.CLARA_SH.encode("utf-8")

    bin_bytes = bin_path.read_bytes()
    verify_arm_static_elf(bin_bytes)

    if b"\r" in clara_sh_bytes:
        raise ValueError("CLARA_SH contains CR bytes (must be LF-only)")

    ota_zip_path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(ota_zip_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        zf.writestr("clara-aios", bin_bytes)
        zf.writestr("clara.sh", clara_sh_bytes)
        for font_file in sorted(FONTS_DIR.glob("*.ttf")):
            zf.write(font_file, arcname=f"fonts/{font_file.name}")

    zip_bytes = ota_zip_path.read_bytes()
    digest = hashlib.sha256(zip_bytes).hexdigest()
    return ota_zip_path, zip_bytes, digest


def main() -> int:
    args = sys.argv[1:]
    do_build = "--build" in args
    pack_only = "--pack-only" in args
    target = "kindle" if "--kindle" in args else "kobo"
    ip_args = [a for a in args if not a.startswith("--")]

    last_ip_file = ROOT / (".last_kindle_ip" if target == "kindle" else ".last_kobo_ip")
    bin_path = ROOT / "build" / ("clara-aios-kindle" if target == "kindle" else "clara-aios")

    if do_build or not bin_path.is_file():
        print(f"Building {target} ARMv7 static binary...")
        rc = subprocess.call([sys.executable, str(ROOT / "build.py"), f"--{target}"])
        if rc != 0:
            print(f"ERROR: {target} build failed.", file=sys.stderr)
            return rc

    ota_zip_path, payload, sha256_hex = build_ota_zip(target)
    print(f"Packaged ({target}): {ota_zip_path}")
    print(f"Payload: {len(payload)} bytes ({len(payload) / (1024 * 1024):.2f} MB)  sha256: {sha256_hex}")

    if pack_only:
        flag = " --kindle" if target == "kindle" else ""
        print(f"Ready to push tomorrow via: python ota_push.py <{target}-ip>{flag}")
        print("OTA_PACK_VERIFIED")
        return 0

    if ip_args:
        device_ip = ip_args[0].strip()
    elif last_ip_file.is_file():
        device_ip = last_ip_file.read_text(encoding="utf-8").strip()
    else:
        print(f"Usage: python ota_push.py <{target}-ip> [--build] [--kindle] [--pack-only]", file=sys.stderr)
        return 1

    base_url = f"http://{device_ip}:8080"
    print(f"Checking {base_url}/ota-status ...")
    try:
        with urllib.request.urlopen(f"{base_url}/ota-status", timeout=8) as resp:
            status_data = json.loads(resp.read().decode("utf-8"))
            print("Device status:", status_data)
            if not status_data.get("otaReady"):
                print("ERROR: Device reported otaReady=false", file=sys.stderr)
                return 1
    except Exception as exc:
        print(f"ERROR: Could not reach {target} at {base_url}: {exc}", file=sys.stderr)
        return 1

    req = urllib.request.Request(
        f"{base_url}/ota-update",
        data=payload,
        method="POST",
        headers={
            "Content-Type": "application/octet-stream",
            "X-Clara-Sha256": sha256_hex,
        },
    )
    print(f"Uploading OTA package to {base_url}/ota-update ...")
    try:
        with urllib.request.urlopen(req, timeout=60) as resp:
            body = resp.read().decode("utf-8")
            result = json.loads(body)
            print("Device response:", result)
            if not result.get("ok"):
                print("ERROR: Device rejected OTA update:", result, file=sys.stderr)
                return 1
    except urllib.error.HTTPError as exc:
        print(f"ERROR: HTTP {exc.code}: {exc.read().decode('utf-8', errors='replace')}", file=sys.stderr)
        return 1

    last_ip_file.write_text(device_ip + "\n", encoding="utf-8")
    print("OTA_DEPLOY_VERIFIED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
