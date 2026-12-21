# Clara AIOS

A native C++20 E-Ink AI OS designed for **1072×1448 @ 300 DPI** grayscale E-Ink displays, supporting both **Kobo Clara 2E** and **Kindle Paperwhite 3 (7th Gen, DP75SDI)**.

## Highlights

- **Fast Native E-Ink Reader & Workspace:** EPUB, KEPUB, CBZ, FB2, RTF, HTML, and PDF support with crisp typography, split-screen AI synthesis, Knowledge Graph, SM-2 Flashcards, Markdown Notebook, and Command Palette.
- **Reading:** Full-screen pages with the book's own formatting, pictures and table of contents. Tap the sides to turn pages, the middle for the menu (contents, bookmarks, progress slider, text settings), the top right corner to bookmark; swipe up or down along the left edge for brightness. Hold a word for its definition, and drag to select more text to highlight, add a note, search or ask the AI. The offline English dictionary is made from [WordNet](assets/dictionary/LICENSE-WordNet.txt).
- **Library:** Shows books only, with covers, last opened first; loose text, web and picture files sit under **Files**. Filter by unread or read, and hold a book to open it, mark it read, hide it, or move a text file to Books. Hidden books stay on the device and are listed under **Hidden**.
- **Clara Vibe Studio (Lua 5.4.7 Sandbox):** Build and refine custom native E-Ink apps directly on-device or from the `:8080/studio` companion web UI.
  - Sandboxed Lua 5.4.7 runtime with a 600k instruction watchdog.
  - Swiss/Braun E-Ink UI & vector SDK (`card`, `button`, `pill`, `badge`, `kpi`, `sparkline`, `bar_chart`, `radar_scope`, `aircraft_icon`, `arrow`, `geocode`, `haversine_km`, `json_decode`/`json_encode`, `http_get`/`http_post_json`).
  - Powered by the Gemini Interactions API (`gemini-4-helium`, `thinking_level: "xhigh"`, `max_output_tokens: 65536`, unescaped `===MANIFEST_JSON===` / `===LUA_CODE===` / `===END===` framing, and up to 2 dry-run auto-heal retries).
- **Bundled SkyWatch Radar (`flight-radar`):** Live overhead aircraft radar using keyless `opendata.adsb.fi` (with `opensky-network.org` fallback) and Nominatim/Open-Meteo geocoding.
- **Phone-Style GitHub Releases OTA:** Check for updates right from **Advanced Settings → Hardware & AI → System Update**, download the matching device release, verify SHA-256 + static ARM ELF integrity, back up the previous binary, and restart automatically.

## Supported Devices, Branches & Releases

| Device | Branch | Release Tag | Release Assets |
| :--- | :--- | :--- | :--- |
| Kobo Clara 2E | `clara-2e` | [`v4.3-clara-2e`](https://github.com/sanzharid/clara-aios/releases/tag/v4.3-clara-2e) | `clara-ota.zip`, `clara-aios`, `SHA256SUMS-clara-2e.txt` |
| Kindle Paperwhite 3 (7th Gen, DP75SDI) | `kindle-pw3` | [`v4.3-kindle-pw3`](https://github.com/sanzharid/clara-aios/releases/tag/v4.3-kindle-pw3) | `clara-ota-kindle.zip`, `clara-aios-kindle`, `SHA256SUMS-kindle-pw3.txt` |

The `main` branch holds the unified cross-platform source.

---

## Installation — Kobo Clara 2E

### Prerequisites
- A Kobo Clara 2E connected via USB.
- [NickelMenu](https://pgaskin.net/NickelMenu/) installed (`.adds/nm/doc` present).

### Option A: Automated USB Install (recommended if building/deploying locally)
```bash
python deploy.py D:/    # Replace D:/ with your Kobo mount path
```
This installs `.adds/clara/` (binary, fonts, static `curl`, `cacert.pem`, launcher scripts) and `.adds/nm/clara` while preserving your books and existing `.clara/config.json`.

### Option B: Manual Install from GitHub Releases
1. Download `clara-ota.zip` from the [`v4.3-clara-2e` release](https://github.com/sanzharid/clara-aios/releases/tag/v4.3-clara-2e).
2. Extract its contents (`clara-aios`, `clara.sh`, and `fonts/*.ttf`) into `<KOBO>/.adds/clara/`.
3. Also copy `nickel.sh` (see `NICKEL_SH` in `deploy.py`), a static ARM `curl`, and `cacert.pem` into `<KOBO>/.adds/clara/`.
4. Create `<KOBO>/.adds/nm/clara` (LF line endings only) with:
   ```text
   menu_item :main :Clara AIOS :cmd_spawn :quiet :/bin/sh /mnt/onboard/.adds/clara/clara.sh
   ```
5. Safely eject your Kobo and tap **NickelMenu → Clara AIOS** to launch.

---

## Installation — Kindle Paperwhite 3 (7th Gen, DP75SDI)

### Prerequisites
- A **jailbroken** Kindle Paperwhite 3 (7th Gen, DP75SDI) with **KUAL** installed.
- Kindle mounted via USB.

### Option A: Automated USB Install (recommended)
```bash
python deploy_kindle.py D:/    # Replace D:/ with your Kindle mount path
```
This installs `/mnt/us/clara/` and the KUAL menu entry `/mnt/us/extensions/clara/` without modifying your books, KUAL, or KOReader.

### Option B: Manual Install from GitHub Releases
1. Download `clara-ota-kindle.zip` from the [`v4.3-kindle-pw3` release](https://github.com/sanzharid/clara-aios/releases/tag/v4.3-kindle-pw3).
2. Extract `clara-aios` (renamed from `clara-aios-kindle` if downloading the raw binary), `clara.sh`, and `fonts/*.ttf` into `<KINDLE>/clara/` (`/mnt/us/clara/`).
3. Ensure static ARM `curl` and `cacert.pem` are present in `<KINDLE>/clara/`.
4. Create the KUAL extension in `<KINDLE>/extensions/clara/` (see `deploy_kindle.py` for `config.xml` and `menu.json`) pointing to `/bin/sh /mnt/us/clara/clara.sh --kual`.
5. Safely eject your Kindle, open **KUAL**, and select **Clara AIOS**.

---

## Over-The-Air (OTA) Updates

### Phone-Style Updates from GitHub Releases (Recommended)
1. Connect your e-reader to Wi-Fi.
2. Open **Advanced Settings → Hardware & AI**.
3. Tap **Check** on the **System Update (v<current>)** card.
   - Clara AIOS queries the public GitHub Releases API and automatically filters for your device channel (`-clara-2e` on Kobo, `-kindle-pw3` on Kindle).
4. If a newer stable release is available, the button changes to **Install**. Tap it to:
   - Download the matching `SHA256SUMS-*.txt` first. If the release has no checksum file, or the file does not list the zip, nothing is installed.
   - Download the release zip (`clara-ota.zip` or `clara-ota-kindle.zip`) and check its size matches the release asset.
   - Verify the SHA-256 digest and validate that `clara-aios` is a static 32-bit ARM ELF executable (no `PT_INTERP`).
   - Save a `.bak` backup of the previous binary, apply the update atomically, and restart automatically.

### Publishing a Release (automatic)
**Releases are hands-off.** Every push to `main` that changes the app (`src/`, `assets/`, build or packaging scripts) runs the **Release** workflow (`.github/workflows/release.yml`). It runs the host tests, builds both devices, and publishes `v<next>-clara-2e` and `v<next>-kindle-pw3`. Devices then offer the update under **System Update**. Docs-only or CI-only pushes don't release.

`<next>` is the newest published version with its last number bumped (`4.4` → `4.4.1` → `4.4.2`). For a bigger jump, set it once with `python release.py --bump 4.5`, commit and push; the next release uses 4.5 and patches continue from there. Release notes list the commits since the previous release.

Devices only see **stable, non-draft** releases whose tag ends in `-clara-2e` or `-kindle-pw3`, and only install assets with exactly the names above. `release.py` checks each binary carries the version it is released as (otherwise devices would install it and keep offering the same update) and refuses to reuse an existing tag. Each release is created as a draft, the zip, binary and `SHA256SUMS` are uploaded, and only then is it published, so a device never sees a half-uploaded release.

Running it by hand still works (needs `GH_TOKEN`/`GITHUB_TOKEN` or `gh auth login`):

```bash
python release.py --auto-version --dry-run   # build both, stage files in dist/<tag>/, publish nothing
python release.py --auto-version             # build and publish
```

### Local Wi-Fi Push & Pull URL Fallback
- **Push from PC:**
  ```bash
  python ota_push.py <kobo-ip>
  python ota_push.py --kindle <kindle-ip>
  ```
- **Pull URL on-device:** In **Advanced Settings → Hardware & AI → OTA Update (Wi-Fi)**, tap **Pull URL** and enter any direct HTTP/HTTPS URL to a `clara-ota*.zip` or raw `clara-aios` binary.

---

## Gemini API Key & Clara Vibe Studio

- **Setting your Gemini API Key:** Enter it directly on-device via **Advanced Settings → Hardware & AI → Gemini API Key** (or place it in `.clara/gemini_api_key.txt` on the reader). Never commit API keys.
- **Vibe Studio:** Open **Apps** in the bottom bar or **Vibe Studio** on Workspace Page 2 (or browse to `http://<device-ip>:8080/studio` on the same Wi-Fi network) to generate, preview, and refine native Lua E-Ink apps.
- **Bottom bar:** The **Apps** button lists your vibe coded apps. Hold any button in the bottom bar (or open **Quick Settings → Customize Bottom Bar**) to change what it opens: any screen, or one of your own apps.
- **SkyWatch Radar (`flight-radar`):** Included out of the box. Open its **Setup** screen to set your home location/address and scan radius.

---

## Building from Source

Builds run on Linux, macOS or Windows with Python 3.10+ and `git`. Zig comes from the `ziglang` pip package, and the other dependencies (FBInk, miniz, stb_truetype, ArduinoJson) are fetched at pinned commits / SHA-256 by `tools/fetch_deps.py` into `deps/`.

```bash
pip install -r requirements-build.txt   # Zig 0.15.2
python tools/fetch_deps.py              # pinned deps into ./deps

# Build and run host unit tests (renders UI previews into preview_out/)
python build.py --test

# Cross-compile static ARMv7 binaries
python build.py --kobo      # build/clara-aios
python build.py --kindle    # build/clara-aios-kindle

# Package OTA zip archives only
python ota_push.py --pack-only
python ota_push.py --pack-only --kindle

# Stage (or publish) GitHub releases for both devices; see "Publishing a Release"
python release.py --build --dry-run
```

If a `crossmux-kobo` toolchain directory sits next to this repo (or `CROSSMUX_ROOT` points to one), `build.py` uses it instead of `deps/`. Set `CLARA_DEPS_DIR` to force a specific deps directory, `ZIG` to use a specific Zig binary, and `CLARA_SAMPLE_BOOKS` (path-separated list) to add sample books to host previews.

GitHub Actions (`.github/workflows/build.yml`) runs the host tests and builds both device binaries and OTA zips on every push and pull request; download them from the run's artifacts.

---

## Security & Privacy

- API keys (`gemini_api_key.txt`) and per-app secrets (`secrets.json`) are stored **strictly locally** on your e-reader and are never transmitted in Vibe Studio prompts or committed to this repository.
- GitHub Releases OTA downloads require no tokens or authentication because this repository is public.
- OTA updates strictly verify SHA-256 checksums, reject dynamic ELFs, enforce LF-only shell scripts, and keep `.bak` backups on-device.
