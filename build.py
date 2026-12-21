#!/usr/bin/env python3
"""Build Clara AIOS for Host Tests (--test/--host), Windows Emulator (--emulator), Kobo (--kobo), or Kindle (--kindle)."""

from concurrent.futures import ThreadPoolExecutor, as_completed
import hashlib
import os
import re
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import zlib

ROOT = Path(__file__).resolve().parent
CROSSMUX_ROOT = Path(os.environ.get("CROSSMUX_ROOT", str(ROOT.parent / "crossmux-kobo")))
# Pinned dependencies fetched by tools/fetch_deps.py. Used when no crossmux-kobo toolchain is present.
DEPS_DIR = Path(os.environ.get("CLARA_DEPS_DIR", str(ROOT / "deps")))
USE_CROSSMUX = "CLARA_DEPS_DIR" not in os.environ and (CROSSMUX_ROOT / "FBInk").is_dir()

if USE_CROSSMUX:
    FBINK = CROSSMUX_ROOT / "FBInk"
    STB_DIR = CROSSMUX_ROOT / "crossmux" / "freeink-sdk" / "libs" / "font" / "FreeInkFont" / "third_party" / "stb"
    MINIZ_DIR = CROSSMUX_ROOT / "crossmux" / "lib" / "miniz" / "third_party"
    ARDUINOJSON_INC = CROSSMUX_ROOT / "deps" / "ArduinoJson" / "src"
else:
    FBINK = DEPS_DIR / "FBInk"
    STB_DIR = DEPS_DIR / "stb"
    MINIZ_DIR = DEPS_DIR / "miniz"
    ARDUINOJSON_INC = DEPS_DIR / "ArduinoJson" / "src"


def zig_command() -> list[str]:
    """Locate Zig: $ZIG, the crossmux-kobo copy, `zig` on PATH, then the `ziglang` pip package."""
    env_zig = os.environ.get("ZIG")
    if env_zig:
        return [env_zig]
    crossmux_zig = CROSSMUX_ROOT / "tools" / "zig" / ("zig.exe" if os.name == "nt" else "zig")
    if crossmux_zig.exists():
        return [str(crossmux_zig)]
    path_zig = shutil.which("zig")
    if path_zig:
        return [path_zig]
    return [sys.executable, "-m", "ziglang"]


def check_deps() -> bool:
    required = [FBINK / "fbink.c", STB_DIR / "stb_truetype.h", MINIZ_DIR / "miniz.c", ARDUINOJSON_INC / "ArduinoJson.h"]
    missing = [p for p in required if not p.exists()]
    if missing:
        print("Missing build dependencies:", file=sys.stderr)
        for p in missing:
            print(f"  {p}", file=sys.stderr)
        print("Run `python tools/fetch_deps.py` (or set CROSSMUX_ROOT to a crossmux-kobo checkout).", file=sys.stderr)
        return False
    return True


BUILD = ROOT / "build"


def write_png_gray(path: Path, w: int, h: int, gray_bytes: bytes) -> None:
    def chunk(tag: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0)
    raw = bytearray()
    for row in range(h):
        raw.append(0)
        raw.extend(gray_bytes[row * w : (row + 1) * w])
    idat = zlib.compress(bytes(raw), level=6)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", b"")
    path.write_bytes(png)


def convert_pgms_to_pngs(out_dir: Path) -> None:
    for pgm in sorted(out_dir.glob("*.pgm")):
        data = pgm.read_bytes()
        nl1 = data.find(b"\n")
        nl2 = data.find(b"\n", nl1 + 1)
        nl3 = data.find(b"\n", nl2 + 1)
        w, h = map(int, data[nl1 + 1 : nl2].decode("ascii").split())
        pixels = data[nl3 + 1 :]
        png_path = pgm.with_suffix(".png")
        write_png_gray(png_path, w, h, pixels)
        print(f"PNG rendered: {png_path.name} ({w}x{h})")


def common_sources() -> list[Path]:
    lua_dir = ROOT / "src" / "third_party" / "lua"
    lua_sources = sorted(
        p for p in lua_dir.glob("*.c")
        if p.name not in {"lua.c", "luac.c", "onelua.c"}
    )
    return [
        ROOT / "src" / "main.cpp",
        ROOT / "src" / "App.cpp",
        ROOT / "src" / "gfx" / "Canvas.cpp",
        ROOT / "src" / "gfx" / "FontEngine.cpp",
        ROOT / "src" / "gfx" / "PageLayout.cpp",
        ROOT / "src" / "gfx" / "QrCode.cpp",
        ROOT / "src" / "core" / "ClockSettings.cpp",
        ROOT / "src" / "core" / "DataStore.cpp",
        ROOT / "src" / "core" / "BookLibrary.cpp",
        ROOT / "src" / "core" / "BookMarkup.cpp",
        ROOT / "src" / "core" / "BookSearch.cpp",
        ROOT / "src" / "core" / "Dictionary.cpp",
        ROOT / "src" / "core" / "ImageDecoder.cpp",
        ROOT / "src" / "core" / "AiEngine.cpp",
        ROOT / "src" / "net" / "FileDropServer.cpp",
        ROOT / "src" / "net" / "OtaUpdater.cpp",
        ROOT / "src" / "net" / "OpdsClient.cpp",
        ROOT / "src" / "net" / "Sntp.cpp",
        ROOT / "src" / "net" / "WebBrowser.cpp",
        ROOT / "src" / "vibe" / "VibeRuntime.cpp",
        ROOT / "src" / "vibe" / "VibeStudio.cpp",
        ROOT / "src" / "ui" / "UiChrome.cpp",
        ROOT / "src" / "ui" / "Dock.cpp",
        ROOT / "src" / "ui" / "ScreensCore.cpp",
        ROOT / "src" / "ui" / "ScreensReader.cpp",
        ROOT / "src" / "ui" / "ReaderSelection.cpp",
        ROOT / "src" / "ui" / "ScreensApps.cpp",
        ROOT / "src" / "ui" / "ScreensVibe.cpp",
        ROOT / "src" / "ui" / "Overlays.cpp",
        MINIZ_DIR / "miniz.c",
        *lua_sources,
    ]


def include_flags() -> list[str]:
    incs = [
        ROOT / "src",
        ROOT / "src" / "platform",
        ROOT / "src" / "third_party" / "lua",
        STB_DIR,
        MINIZ_DIR,
        ARDUINOJSON_INC,
        FBINK,
    ]
    return [f"-I{d}" for d in incs]


def stage_sample_books() -> Path:
    books_dir = ROOT / "preview_books"
    books_dir.mkdir(exist_ok=True)
    for sample in (
        *(Path(p) for p in os.environ.get("CLARA_SAMPLE_BOOKS", "").split(os.pathsep) if p),
        CROSSMUX_ROOT / "tools" / "Say Hello to Black Jack Vol 01.cbz",
    ):
        if sample.exists() and not (books_dir / sample.name).exists():
            shutil.copy2(sample, books_dir / sample.name)
    return books_dir


def build_target(mode: str) -> int:
    if not check_deps():
        return 1
    zig = zig_command()
    obj_dir = BUILD / f"obj_{mode}"
    obj_dir.mkdir(parents=True, exist_ok=True)

    sources = common_sources()
    extra_libs = []
    if mode == "host":
        sources.append(ROOT / "src" / "platform" / "HostPlatform.cpp")
        target_flags = []
        mode_defines = ["-DCLARA_HOST_PREVIEW=1", "-UNDEBUG"]
        out_bin = BUILD / ("clara_test.exe" if os.name == "nt" else "clara_test")
        extra_libs = ["-lws2_32"] if os.name == "nt" else ["-lpthread"]
    elif mode == "emulator":
        sources.append(ROOT / "src" / "platform" / "Win32EmulatorPlatform.cpp")
        target_flags = []
        mode_defines = ["-DCLARA_WIN32_EMULATOR=1"]
        out_bin = BUILD / "clara_emulator.exe"
        extra_libs = ["-lgdi32", "-luser32", "-lws2_32"]
    elif mode == "kindle":
        sources.extend([
            ROOT / "src" / "platform" / "KindlePlatform.cpp",
            FBINK / "fbink.c",
            FBINK / "cutef8" / "utf8.c",
            FBINK / "cutef8" / "dfa.c",
        ])
        target_flags = ["-target", "arm-linux-musleabihf", "-mcpu=cortex_a9"]
        mode_defines = [
            "-D__LINUX__=1",
            "-DCLARA_KINDLE=1",
            "-DFBINK_FOR_KINDLE=1",
            "-DFBINK_MINIMAL=1",
            "-DFBINK_WITH_INPUT=1",
            '-DFBINK_VERSION="clara-aios"',
        ]
        out_bin = BUILD / "clara-aios-kindle"
        extra_libs = ["-lpthread"]
    else:
        sources.extend([
            ROOT / "src" / "platform" / "KoboPlatform.cpp",
            FBINK / "fbink.c",
            FBINK / "cutef8" / "utf8.c",
            FBINK / "cutef8" / "dfa.c",
        ])
        target_flags = ["-target", "arm-linux-musleabihf", "-mcpu=cortex_a9"]
        mode_defines = [
            "-D__LINUX__=1",
            "-DFBINK_FOR_KOBO=1",
            "-DFBINK_MINIMAL=1",
            "-DFBINK_WITH_INPUT=1",
            '-DFBINK_VERSION="clara-aios"',
        ]
        out_bin = BUILD / "clara-aios"
        extra_libs = ["-lpthread"]

    common_defs = [
        "-DMINIZ_NO_ZLIB_COMPATIBLE_NAMES=1",
        "-DARDUINOJSON_ENABLE_STD_STRING=1",
        # ArduinoJson caps strings at 65535 chars by default. Gemini replies (Vibe Studio
        # Lua code, thought signatures) can be longer, which failed with NoMemory.
        "-DARDUINOJSON_STRING_LENGTH_SIZE=4",
        *mode_defines,
    ]
    # release.py sets CLARA_VERSION to stamp an automatic release version into the binary
    # without editing src/net/OtaUpdater.h (whose CLARA_VERSION_STR is only the default).
    version_override = os.environ.get("CLARA_VERSION", "").strip()
    if version_override:
        if not re.fullmatch(r"\d+(\.\d+){1,3}", version_override):
            raise SystemExit(f"CLARA_VERSION must be dotted numbers, got {version_override!r}")
        common_defs.append(f'-DCLARA_VERSION_STR="{version_override}"')
    dictionary = ROOT / "assets" / "dictionary" / "wordnet.dict"
    common_defs.append(f'-DCLARA_DICTIONARY_FILE="{dictionary.as_posix()}"')
    c_flags = [
        *target_flags,
        "-std=gnu11",
        "-O2",
        "-ffunction-sections",
        "-fdata-sections",
        "-D_GNU_SOURCE",
        "-Wno-unused-function",
        "-Wno-unused-parameter",
        "-Wno-sign-compare",
        "-Wno-implicit-fallthrough",
        "-Wno-empty-body",
        *common_defs,
    ]
    cxx_flags = [
        *target_flags,
        "-std=gnu++20",
        "-O2",
        "-ffunction-sections",
        "-fdata-sections",
        "-Wno-narrowing",
        "-Wno-deprecated-declarations",
        *common_defs,
    ]
    incs = include_flags()
    newest_hdr = max((h.stat().st_mtime for h in (ROOT / "src").rglob("*.h")), default=0.0)

    def obj_for(src: Path) -> Path:
        # Objects built with a different version stamp must not be reused.
        h = hashlib.sha1(f"{src}|{version_override}".encode("utf-8")).hexdigest()[:10]
        return obj_dir / f"{src.stem}.{h}.o"

    def compile_one(src: Path) -> tuple[Path, Path, int, str]:
        obj = obj_for(src)
        is_c = src.suffix == ".c"
        newest = max(src.stat().st_mtime, newest_hdr)
        if src.name == "Dictionary.cpp":
            newest = max(newest, dictionary.stat().st_mtime)
        if obj.exists() and obj.stat().st_mtime >= newest:
            return src, obj, 0, ""
        cmd = [
            *zig,
            "cc" if is_c else "c++",
            *(c_flags if is_c else cxx_flags),
            *incs,
            "-c",
            str(src),
            "-o",
            str(obj),
        ]
        proc = subprocess.run(cmd, capture_output=True, text=True)
        return src, obj, proc.returncode, (proc.stdout or "") + (proc.stderr or "")

    print(f"Compiling {len(sources)} translation units ({mode})...")
    errors = []
    with ThreadPoolExecutor(max_workers=max(2, min(os.cpu_count() or 4, 8))) as pool:
        futs = [pool.submit(compile_one, s) for s in sources]
        for fut in as_completed(futs):
            src, obj, rc, out = fut.result()
            if rc != 0:
                errors.append((src, out))
                print(f"FAIL: {src.name}")
            else:
                print(f"OK: {src.name}")

    if errors:
        for src, out in errors:
            print(f"\n--- {src} ---\n{out}", file=sys.stderr)
        return 1

    objs = [obj_for(s) for s in sources]
    rsp = BUILD / f"objects_{mode}.rsp"
    rsp.write_text("\n".join(str(o).replace("\\", "/") for o in objs), encoding="utf-8")

    link_cmd = [*zig, "c++", *target_flags]
    if mode in {"kobo", "kindle"}:
        link_cmd.extend(["-static", "-Wl,-z,stack-size=2097152", "-Wl,--gc-sections", "-Wl,--strip-all"])
    link_cmd.extend([f"@{rsp}", "-lm", *extra_libs, "-o", str(out_bin)])

    proc = subprocess.run(link_cmd, capture_output=True, text=True)
    if proc.returncode != 0:
        print("LINK FAILED:", proc.stdout, proc.stderr, file=sys.stderr)
        return proc.returncode

    print(f"BUILT: {out_bin} ({out_bin.stat().st_size / (1024 * 1024):.2f} MB)")

    if mode == "host":
        books_dir = stage_sample_books()
        run_proc = subprocess.run([str(out_bin), str(ROOT), str(books_dir)], capture_output=True, text=True)
        print(run_proc.stdout)
        if run_proc.stderr:
            print(run_proc.stderr, file=sys.stderr)
        if run_proc.returncode != 0:
            return run_proc.returncode
        convert_pgms_to_pngs(ROOT / "preview_out")
    elif mode == "emulator":
        stage_sample_books()

    return 0


def main() -> int:
    mode = "host"
    if len(sys.argv) > 1:
        arg = sys.argv[1].lstrip("-").lower()
        if arg in {"host", "test"}:
            mode = "host"
        elif arg in {"emulator", "emu"}:
            mode = "emulator"
        elif arg == "kobo":
            mode = "kobo"
        elif arg == "kindle":
            mode = "kindle"
        else:
            print("Usage: build.py [--test|--host|--emulator|--kobo|--kindle]", file=sys.stderr)
            return 1
    return build_target(mode)


if __name__ == "__main__":
    raise SystemExit(main())
