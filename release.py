#!/usr/bin/env python3
"""Publish Clara AIOS OTA releases to GitHub for the Kobo Clara 2E and the Kindle PW3.

Devices find updates through the GitHub Releases API (see src/net/OtaUpdater.h). Each device
only looks at stable releases whose tag ends with its channel suffix, and only installs an
asset that is listed in that release's SHA256SUMS file. This script produces exactly that:

  tag v<version>-clara-2e     assets: clara-ota.zip, clara-aios, SHA256SUMS-clara-2e.txt
  tag v<version>-kindle-pw3   assets: clara-ota-kindle.zip, clara-aios-kindle, SHA256SUMS-kindle-pw3.txt

<version> comes from CLARA_VERSION_STR in src/net/OtaUpdater.h, or from --auto-version (which
passes it to build.py as CLARA_VERSION). Every binary must carry the matching
CLARA_AIOS_VERSION= marker. That stops a stale build from being shipped
under a new tag, which would make devices offer the same update again after installing it.

Normally this runs by itself: the "Release" GitHub Actions workflow calls
`release.py --build --auto-version` on every push to main that changes the app, so each
merge becomes a new OTA release. --auto-version takes the newest published version and
bumps its last number (4.4 -> 4.4.1 -> 4.4.2), unless CLARA_VERSION_STR in OtaUpdater.h
is already higher (bump that by hand only for a bigger jump such as 4.5 or 5.0).

Usage:
  python release.py --bump 4.4            # set the version in OtaUpdater.h, then commit + push
  python release.py --build --dry-run     # build both targets and stage files in dist/
  python release.py --build               # build, stage and publish both releases
  python release.py --targets kindle      # only one device

Or run the "Release" workflow in GitHub Actions (Actions tab > Release > Run workflow),
which does the same build-and-publish with the repo's own token.

Publishing needs a token with contents:write on the repo, from GH_TOKEN, GITHUB_TOKEN or
`gh auth token`. Releases are created as drafts, filled with assets, then published, so a
device never sees a release that is missing its checksum file.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import urllib.error
import urllib.parse
import urllib.request

ROOT = Path(__file__).resolve().parent
HEADER = ROOT / "src" / "net" / "OtaUpdater.h"
DIST = ROOT / "dist"
DEFAULT_REPO = "sanzharid/clara-aios"
API = os.environ.get("CLARA_GITHUB_API", "https://api.github.com")
UPLOADS = os.environ.get("CLARA_GITHUB_UPLOADS", "https://uploads.github.com")

# Must match the kOta* constants in src/net/OtaUpdater.h.
TARGETS = {
    "kobo": {
        "channel": "clara-2e",
        "label": "Kobo Clara 2E",
        "bin": "clara-aios",
        "zip": "clara-ota.zip",
        "sha": "SHA256SUMS-clara-2e.txt",
    },
    "kindle": {
        "channel": "kindle-pw3",
        "label": "Kindle Paperwhite 3",
        "bin": "clara-aios-kindle",
        "zip": "clara-ota-kindle.zip",
        "sha": "SHA256SUMS-kindle-pw3.txt",
    },
}

VERSION_RE = re.compile(r'^#define CLARA_VERSION_STR "([^"]+)"$', re.M)


def die(msg: str) -> "None":
    print(f"ERROR: {msg}", file=sys.stderr)
    raise SystemExit(1)


def read_version() -> str:
    m = VERSION_RE.search(HEADER.read_text(encoding="utf-8"))
    if not m:
        die(f"CLARA_VERSION_STR not found in {HEADER}")
    return m.group(1)


def check_version_format(version: str) -> None:
    if not re.fullmatch(r"\d+(\.\d+){1,3}", version):
        die(f"Version must be dotted numbers like 4.4 or 4.4.1, got {version!r}")


def bump_version(new: str) -> None:
    check_version_format(new)
    text = HEADER.read_text(encoding="utf-8")
    text = VERSION_RE.sub(f'#define CLARA_VERSION_STR "{new}"', text, count=1)
    HEADER.write_text(text, encoding="utf-8")
    print(f"Set CLARA_VERSION_STR to {new} in {HEADER.relative_to(ROOT)}.")
    print("Commit and push that change, then run: python release.py --build")


def version_key(v: str) -> tuple[int, ...]:
    parts = [int(x) for x in v.split(".")]
    while len(parts) > 1 and parts[-1] == 0:
        parts.pop()
    return tuple(parts)


def next_patch(v: str) -> str:
    parts = [int(x) for x in v.split(".")]
    if len(parts) == 2:
        parts.append(1)
    else:
        parts[-1] += 1
    return ".".join(str(x) for x in parts)


def latest_published_version(repo: str, token: str) -> str | None:
    """Highest version among existing releases (drafts included) on any device channel."""
    best: str | None = None
    page = 1
    suffixes = tuple(f"-{spec['channel']}" for spec in TARGETS.values())
    while True:
        status, rels = api("GET", f"{API}/repos/{repo}/releases?per_page=100&page={page}", token)
        if status != 200:
            die(f"Listing releases failed (HTTP {status}): {rels}")
        if not rels:
            break
        for rel in rels:
            tag = rel.get("tag_name", "")
            for suf in suffixes:
                if tag.startswith("v") and tag.endswith(suf):
                    v = tag[1:-len(suf)]
                    if re.fullmatch(r"\d+(\.\d+){1,3}", v) and (
                            best is None or version_key(v) > version_key(best)):
                        best = v
        page += 1
    return best


def auto_version(repo: str, token: str) -> str:
    header = read_version()
    latest = latest_published_version(repo, token)
    if latest is None or version_key(header) > version_key(latest):
        version = header
        why = "OtaUpdater.h is ahead of the published releases"
    else:
        version = next_patch(latest)
        why = f"latest published is {latest}"
    print(f"Auto version: {version} ({why})")
    return version


def git(*args: str) -> str:
    return subprocess.check_output(["git", *args], cwd=ROOT, text=True).strip()


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def stage_target(target: str, version: str, build: bool) -> Path:
    """Build (optionally), verify and package one target into dist/<tag>/."""
    sys.path.insert(0, str(ROOT))
    import ota_push  # reuses the exact packaging used for Wi-Fi pushes

    spec = TARGETS[target]
    bin_path = ROOT / "build" / spec["bin"]
    if build or not bin_path.is_file():
        print(f"Building {target}...")
        env = dict(os.environ, CLARA_VERSION=version)
        rc = subprocess.call([sys.executable, str(ROOT / "build.py"), f"--{target}"], cwd=ROOT, env=env)
        if rc != 0:
            die(f"{target} build failed")

    bin_bytes = bin_path.read_bytes()
    marker = f"CLARA_AIOS_VERSION={version}".encode() + b"\0"
    if marker not in bin_bytes:
        found = re.search(rb"CLARA_AIOS_VERSION=([0-9.]+)\0", bin_bytes)
        have = found.group(1).decode() if found else "none"
        die(f"{bin_path.name} was built as version {have}, not {version}. Rebuild with --build.")

    zip_path, _zip_bytes, _digest = ota_push.build_ota_zip(target)

    tag = f"v{version}-{spec['channel']}"
    out = DIST / tag
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)
    shutil.copy2(zip_path, out / spec["zip"])
    shutil.copy2(bin_path, out / spec["bin"])
    lines = [f"{sha256_file(out / name)}  {name}\n" for name in (spec["zip"], spec["bin"])]
    (out / spec["sha"]).write_text("".join(lines), encoding="utf-8", newline="\n")
    print(f"Staged {tag} in {out.relative_to(ROOT)}:")
    for line in lines:
        print("   ", line.rstrip())
    return out


def get_token() -> str:
    for var in ("GH_TOKEN", "GITHUB_TOKEN"):
        if os.environ.get(var):
            return os.environ[var]
    try:
        tok = subprocess.check_output(["gh", "auth", "token"], text=True, stderr=subprocess.DEVNULL).strip()
        if tok:
            return tok
    except (OSError, subprocess.CalledProcessError):
        pass
    die("No GitHub token. Set GH_TOKEN or GITHUB_TOKEN, or log in with `gh auth login`.")
    return ""


def api(method: str, url: str, token: str, body: object | None = None,
        data: bytes | None = None, content_type: str = "application/json") -> tuple[int, object]:
    if body is not None:
        data = json.dumps(body).encode("utf-8")
    req = urllib.request.Request(url, data=data, method=method, headers={
        "Authorization": f"Bearer {token}",
        "Accept": "application/vnd.github+json",
        "X-GitHub-Api-Version": "2022-11-28",
        "User-Agent": "clara-aios-release",
        "Content-Type": content_type,
    })
    try:
        with urllib.request.urlopen(req, timeout=300) as resp:
            raw = resp.read()
            return resp.status, (json.loads(raw) if raw else None)
    except urllib.error.HTTPError as exc:
        raw = exc.read()
        try:
            return exc.code, json.loads(raw)
        except ValueError:
            return exc.code, raw.decode("utf-8", errors="replace")


def publish_target(target: str, version: str, staged: Path, repo: str, commit: str,
                   token: str, notes: str) -> str:
    spec = TARGETS[target]
    tag = f"v{version}-{spec['channel']}"

    status, _ = api("GET", f"{API}/repos/{repo}/releases/tags/{tag}", token)
    if status == 200:
        die(f"Release {tag} already exists. Bump the version (python release.py --bump X).")

    status, rel = api("POST", f"{API}/repos/{repo}/releases", token, body={
        "tag_name": tag,
        "target_commitish": commit,
        "name": f"Clara AIOS v{version} — {spec['label']}",
        "body": notes or f"Clara AIOS v{version} for the {spec['label']}. Install it from Advanced Settings → Hardware & AI → System Update.",
        "draft": True,
        "prerelease": False,
    })
    if status != 201:
        die(f"Creating release {tag} failed (HTTP {status}): {rel}")
    rel_id = rel["id"]

    # Upload the checksum file last so it always describes assets that are already there.
    for name in (spec["zip"], spec["bin"], spec["sha"]):
        data = (staged / name).read_bytes()
        ctype = "text/plain" if name.endswith(".txt") else (
            "application/zip" if name.endswith(".zip") else "application/octet-stream")
        url = f"{UPLOADS}/repos/{repo}/releases/{rel_id}/assets?name={urllib.parse.quote(name)}"
        status, asset = api("POST", url, token, data=data, content_type=ctype)
        if status != 201:
            die(f"Uploading {name} to draft {tag} failed (HTTP {status}): {asset}. "
                "The draft is left on GitHub; delete it before retrying.")
        if asset.get("size") != len(data):
            die(f"GitHub reports {asset.get('size')} bytes for {name}, expected {len(data)}.")
        print(f"  uploaded {name} ({len(data)} bytes)")

    status, rel = api("PATCH", f"{API}/repos/{repo}/releases/{rel_id}", token, body={"draft": False})
    if status != 200:
        die(f"Publishing {tag} failed (HTTP {status}): {rel}")
    print(f"Published {rel.get('html_url', tag)}")
    return tag


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--bump", metavar="VERSION", help="set CLARA_VERSION_STR and exit")
    ap.add_argument("--build", action="store_true", help="rebuild the binaries first")
    ap.add_argument("--targets", default="kobo,kindle", help="comma list: kobo,kindle")
    ap.add_argument("--dry-run", action="store_true", help="stage files in dist/ but do not publish")
    ap.add_argument("--notes", type=Path, help="file with release notes (Markdown)")
    ap.add_argument("--repo", default=os.environ.get("CLARA_REPO", DEFAULT_REPO))
    ap.add_argument("--allow-dirty", action="store_true", help="publish with uncommitted changes")
    ap.add_argument("--auto-version", action="store_true",
                    help="use the next patch after the newest published release (implies --build)")
    args = ap.parse_args()

    if args.bump:
        bump_version(args.bump)
        return 0

    targets = [t.strip() for t in args.targets.split(",") if t.strip()]
    for t in targets:
        if t not in TARGETS:
            die(f"Unknown target {t!r} (use kobo, kindle)")

    token = ""
    if args.auto_version:
        token = get_token()
        version = auto_version(args.repo, token)
        args.build = True  # the binary must be stamped with the new version
    else:
        version = read_version()
        print(f"Clara AIOS version {version} (from {HEADER.relative_to(ROOT)})")
    check_version_format(version)

    commit = ""
    if not args.dry_run:
        # Refuse before building so a bad state doesn't cost a full build.
        if not args.allow_dirty and git("status", "--porcelain", "--untracked-files=no"):
            die("Working tree has uncommitted changes. Commit them first (or pass --allow-dirty).")
        commit = git("rev-parse", "HEAD")
        # In GitHub Actions the checkout is the pushed commit itself, so skip the remote check.
        if not os.environ.get("GITHUB_ACTIONS") and not git("branch", "-r", "--contains", commit):
            die(f"Commit {commit[:12]} is not pushed to any remote branch. Push it first.")

    staged = {t: stage_target(t, version, args.build) for t in targets}
    if args.dry_run:
        print("Dry run: nothing published.")
        return 0

    token = token or get_token()
    notes = args.notes.read_text(encoding="utf-8") if args.notes else ""
    tags = [publish_target(t, version, staged[t], args.repo, commit, token, notes) for t in targets]
    print("RELEASE_PUBLISHED " + " ".join(tags))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
