#!/usr/bin/env python3
"""Fetch the pinned third-party build dependencies into ./deps (or $CLARA_DEPS_DIR).

This replaces the private `crossmux-kobo` toolchain directory for building on a
fresh Linux/macOS/Windows machine or in CI. Git dependencies are pinned by commit
SHA; plain downloads are pinned by SHA-256. Zig itself comes from the `ziglang`
pip package (see requirements-build.txt), which build.py finds automatically.

Usage:
    python tools/fetch_deps.py           # fetch anything missing
    python tools/fetch_deps.py --force   # wipe ./deps and fetch again
"""

from __future__ import annotations

import hashlib
import io
import os
from pathlib import Path
import shutil
import subprocess
import sys
import urllib.request
import zipfile

ROOT = Path(__file__).resolve().parent.parent
DEPS_DIR = Path(os.environ.get("CLARA_DEPS_DIR", str(ROOT / "deps")))

# name -> (repo URL, commit SHA). Bump the SHA to update a dependency.
GIT_DEPS = {
    # FBInk master: needs the fbink_input_scan() API, which no tagged release has yet.
    "FBInk": ("https://github.com/NiLuJe/FBInk", "bab62e96716ef978dab52048eb4d1c79a8eecfa7"),
    # FBInk's font8x8 submodule (the only one a FBINK_MINIMAL build needs).
    "FBInk/font8x8": ("https://github.com/NiLuJe/font8x8", "fa74831b9076805271cdedc0ee12137aa548e524"),
    # ArduinoJson v7.4.2
    "ArduinoJson": ("https://github.com/bblanchon/ArduinoJson", "733bc4ee82630c88c0a619a883cd3a206efae977"),
}

# Plain downloads: (URL, SHA-256, destination dir, members to extract from a zip or None for a single file)
FILE_DEPS = [
    (
        "https://github.com/richgel999/miniz/releases/download/3.0.2/miniz-3.0.2.zip",
        "ada38db0b703a56d3dd6d57bf84a9c5d664921d870d8fea4db153979fb5332c5",
        "miniz",
        ["miniz.c", "miniz.h", "LICENSE"],
    ),
    (
        "https://raw.githubusercontent.com/nothings/stb/21866938dc8288aec83f31bb02e655a0d3847cd7/stb_truetype.h",
        "428cfe93520f2aed5e413a220b0db5bba5b17e2ebe5a64e4a8efa9eeeb67ec5f",
        "stb",
        None,
    ),
]


def git(*args: str, cwd: Path) -> str:
    return subprocess.run(["git", *args], cwd=cwd, check=True, capture_output=True, text=True).stdout.strip()


def fetch_git(name: str, url: str, sha: str) -> None:
    dest = DEPS_DIR / name
    if (dest / ".git").exists():
        try:
            if git("rev-parse", "HEAD", cwd=dest) == sha:
                print(f"ok      {name} @ {sha[:12]}")
                return
        except subprocess.CalledProcessError:
            pass
        shutil.rmtree(dest)
    elif dest.exists() and any(dest.iterdir()):
        # A parent checkout (e.g. FBInk) may leave an empty submodule directory behind.
        shutil.rmtree(dest)
    dest.mkdir(parents=True, exist_ok=True)
    print(f"fetch   {name} @ {sha[:12]}")
    git("init", "-q", cwd=dest)
    git("fetch", "-q", "--depth", "1", url, sha, cwd=dest)
    git("-c", "advice.detachedHead=false", "checkout", "-q", "FETCH_HEAD", cwd=dest)
    got = git("rev-parse", "HEAD", cwd=dest)
    if got != sha:
        raise SystemExit(f"{name}: expected commit {sha}, got {got}")


def fetch_file(url: str, sha256: str, subdir: str, members: list[str] | None) -> None:
    dest = DEPS_DIR / subdir
    stamp = dest / ".sha256"
    names = members or [url.rsplit("/", 1)[-1]]
    if stamp.exists() and sha256 in stamp.read_text().split() and all((dest / n).exists() for n in names):
        print(f"ok      {subdir}/{', '.join(names)}")
        return
    print(f"fetch   {url}")
    with urllib.request.urlopen(url, timeout=120) as resp:
        data = resp.read()
    got = hashlib.sha256(data).hexdigest()
    if got != sha256:
        raise SystemExit(f"{url}: SHA-256 mismatch (expected {sha256}, got {got})")
    dest.mkdir(parents=True, exist_ok=True)
    if members is None:
        (dest / names[0]).write_bytes(data)
    else:
        with zipfile.ZipFile(io.BytesIO(data)) as zf:
            for m in members:
                (dest / Path(m).name).write_bytes(zf.read(m))
    with stamp.open("a", encoding="utf-8") as f:
        f.write(sha256 + "\n")


def main() -> int:
    if "--force" in sys.argv[1:] and DEPS_DIR.exists():
        shutil.rmtree(DEPS_DIR)
    DEPS_DIR.mkdir(parents=True, exist_ok=True)
    for name, (url, sha) in GIT_DEPS.items():
        fetch_git(name, url, sha)
    for url, sha256, subdir, members in FILE_DEPS:
        fetch_file(url, sha256, subdir, members)
    print(f"Dependencies ready in {DEPS_DIR}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
