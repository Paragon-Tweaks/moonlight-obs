<a href="https://paragontweaks.net"><img src="assets/banner.jpg" alt="Paragon Tweaks" width="100%" /></a>

> Built by **[Paragon Tweaks](https://paragontweaks.net)**. Want full-system FPS, latency, BIOS, and network tuning for your gaming & streaming PCs? Check out **[PTU (Paragon Tweaking Utility)](https://paragontweaks.net/utilities)** at https://paragontweaks.net/utilities.

# Moonlight OBS

[![Latest Release](https://img.shields.io/github/v/release/Paragon-Tweaks/moonlight-obs?style=flat-square&color=1f1f1f&labelColor=111111&label=Release)](https://github.com/Paragon-Tweaks/moonlight-obs/releases/latest)
[![License](https://img.shields.io/badge/License-GPLv3-1f1f1f?style=flat-square&labelColor=111111)](LICENSE)
![Platform](https://img.shields.io/badge/Platform-Windows%2010%20%2F%2011%20x64-1f1f1f?style=flat-square&labelColor=111111)
![OBS Studio](https://img.shields.io/badge/OBS%20Studio-33.0%2B-1f1f1f?style=flat-square&labelColor=111111)
![Binary Size](https://img.shields.io/badge/Plugin%20Size-1.3%20MB-1f1f1f?style=flat-square&labelColor=111111)

Stream your Gaming PC straight into OBS Studio on your Streaming PC over LAN with **~3 ms latency**, **zero capture cards**, **zero NDI bloat**, and **zero extra windows** — in a single ~1.3 MB native OBS source plugin powered by **D3D11VA GPU Zero-Copy** and upstream **Moonlight / Sunshine**.

**[Download Latest Release (`MoonlightOBS-Setup-<version>.exe`)](https://github.com/Paragon-Tweaks/moonlight-obs/releases/latest)**

Standard OBS Studio Windows installer (`C:\ProgramData\obs-studio\plugins\moonlight-obs`) — just like DistroAV, with optional automatic Windows Firewall rules and built-in GitHub update alerts.

---

## Why Moonlight OBS Instead of NDI or Window Capture?

Most dual-PC setups either spend $200+ on a capture card (which breaks high-refresh VRR/DSC monitors), run **DistroAV / NDI** (high LAN bandwidth, CPU overhead, and 30–60 ms delay), or awkwardly **Window Capture a separate Moonlight window** (extra desktop compositor copy, broken audio routing, window focus issues).

**Moonlight OBS** embeds the full native Moonlight client (`moonlight-common-c`) directly inside an OBS source — no external Moonlight app required:

| Method | Typical LAN Latency | Extra Window? | Gaming PC Impact | Network Bandwidth (1440p60) | Capture Card Needed? |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **Moonlight OBS (Zero-Copy)** | **~3–5 ms** *(3.2 ms measured)* | **No** | **Hardware NVENC/AMF/QSV** | **40–100 Mbps** *(AV1 / HEVC)* | **No** |
| Moonlight Window Capture | ~15–25 ms | Yes (DWM copy) | Hardware encode | 40–100 Mbps | No |
| DistroAV / NDI | ~30–60 ms | No | High CPU / bandwidth | 150–300+ Mbps | No |
| USB / PCIe Capture Card | ~15–40 ms | No | None (breaks VRR/DSC) | N/A | Yes ($150–$400) |

---

## Key Features

- **Zero-Window Native OBS Source**: Add **Moonlight Stream** directly in OBS (`Sources -> + -> Moonlight Stream`), just like a capture card or DistroAV NDI source. Video and Audio arrive in sync on the same OBS source.
- **True D3D11VA GPU Zero-Copy Pipeline**: Decodes **AV1**, **HEVC (H.265)**, **HEVC Main10 HDR**, and **H.264** on the Streaming PC GPU and converts `NV12 -> BGRA8` (SDR) or `P010 -> RGBA16F` (linear scRGB HDR10) straight in VRAM via `ID3D11VideoProcessor` into a double-buffered shared D3D11 texture (`gs_texture_open_shared`). Zero GPU-to-CPU readback.
- **Permanent One-Time Pairing**: Pairs once with **Sunshine** or **Apollo** via a 4-digit PIN using a persistent RSA-2048 X.509 client certificate and strict TLS certificate pinning — never asks to re-pair on reboot or OBS restart.
- **Automatic LAN Discovery & DHCP Recovery**: Discovers Sunshine/Apollo hosts over multi-NIC mDNS (`_nvstream._tcp.local.`), automatically tracks IP changes by host UUID, and supports **Wake-on-LAN**.
- **Built-in Live Latency Telemetry**: View real-time decode backend, codec, resolution/FPS, host encode time, network reassembly time, GPU decode time, and LAN RTT right inside the source Properties (`Refresh Live Stats`).
- **Dual-PC Safe Session Controls**:
  - **Keep Audio Playing on Gaming PC** enabled by default (`localAudioPlayMode = 1`) so your gaming headset never gets muted.
  - **Disconnect Stream Only (Keep Games Running)** default so closing OBS or switching scenes never kills your game on the Gaming PC.
  - **Resume Running Session** automatic recovery with watchdog auto-reconnect and IDR keyframe requests.
  - **Stereo, 5.1, and 7.1 Opus Audio** decoded natively to float-planar PCM for OBS.
- **Non-Intrusive GitHub Auto-Updater**:
  - Checks GitHub Releases once on OBS startup and shows a clean popup only when a newer version is published.
  - Clicking **Dismiss This Version** suppresses startup popups for that version forever on that PC — you will never be nagged again until the next newer release ships.
  - Includes a manual **Check for Updates** button and startup toggle inside `Tools -> Moonlight Settings`.

---

## Quick Start (Dual-PC Setup)

### 1. Gaming PC (Host)
1. Install **[Sunshine](https://github.com/LizardByte/Sunshine/releases/latest)** (or **Apollo**).
2. Open the Sunshine Web UI (`https://localhost:47990`), set your admin login, and confirm **Desktop** appears under Applications.
3. For lowest latency on NVIDIA/AMD/Intel GPUs:
   - Keep both PCs on wired Ethernet (1GbE or 2.5GbE).
   - Enable **AV1** (RTX 40/50, RX 7000/9000, Intel Arc) or **HEVC** hardware encoding in Sunshine.
   - Set **NVENC Preset = P1** (fastest) and **Low Latency / Ultra-Low Latency** tuning.

### 2. Streaming PC (OBS Studio)
1. Close OBS Studio and run **`MoonlightOBS-Setup-<version>.exe`**.
   - *(Portable option: extract `moonlight-obs-<version>-windows-x64.zip` into `C:\ProgramData\obs-studio\plugins\`.)*
2. Launch **OBS Studio** (`33.0+`).
3. Open **Tools -> Moonlight Settings**:
   - Select your Gaming PC from the **Discovered PC (mDNS)** list (or type its LAN IP) and click **Pair**.
   - Enter the 4-digit PIN shown in OBS into Sunshine's **PIN** tab (`https://<gaming-pc>:47990/pin`).
4. In your OBS Scene, click **Sources -> `+` -> Moonlight Stream**:
   - Select your paired **Host PC** and **Application** (`Desktop`).
   - Pick your desired **Resolution**, **FPS**, **Bitrate** (60–150 Mbps on Gigabit LAN), and **Video Codec** (`AV1` or `HEVC`).
   - Click **OK** — your Gaming PC feed goes live immediately with audio!

---

## Technical Breakdown

- **Protocol & Crypto**: Links unmodified upstream [`moonlight-common-c`](https://github.com/moonlight-stream/moonlight-common-c) statically with `USE_MBEDTLS=ON` against OBS's bundled **MbedTLS 3.6.4** (zero extra runtime DLLs). Implements the full Gen 7+ 5-stage PIN handshake, RSA-2048 X.509v3 identity generation, dynamic `<HttpsPort>` negotiation, and byte-exact DER server certificate pinning.
- **Zero-Copy Video**: Uses OBS's bundled **FFmpeg 8** (`avcodec-62`, `avutil-60`, `swscale-9`) with `AV_HWDEVICE_TYPE_D3D11VA` (explicitly preferring the hardware `"av1"` decoder over software `libdav1d`), paired with a double-buffered `ID3D11VideoProcessor` blitting decoder texture array slices directly into `D3D11_RESOURCE_MISC_SHARED` surfaces opened via OBS's `gs_texture_open_shared()`. Gracefully falls back to CPU BGRA upload if D3D11VA or OpenGL renderer is used.
- **Opus Audio**: Decodes incoming Moonlight Opus multistream packets via FFmpeg's native `"opus"` decoder (RFC 7845 `OpusHead` family 0 / 255) directly into `AV_SAMPLE_FMT_FLTP` -> OBS `AUDIO_FORMAT_FLOAT_PLANAR` at 48 kHz.
- **LAN Discovery**: Multi-NIC UDP multicast mDNS browser (`mjansson/mdns`) probing `_nvstream._tcp.local.` across every active IPv4 adapter, plus automatic UUID-based IP updates when DHCP leases change.
- **GitHub Updater**: Uses Windows native **WinHTTP** (`winhttp.lib`) with system root CAs (no external TLS DLL dependencies) to query GitHub Releases and download the signed Inno Setup `.exe` installer on demand. Config, client keys, paired hosts, and dismissed update versions persist atomically in `%APPDATA%\obs-studio\plugin_config\moonlight-obs\config.json`.

---

## Building from Source & Releasing

Requires **Visual Studio 2022 C++ Build Tools** (MSVC v143, CMake 3.28+, Windows 10/11 SDK) and **Inno Setup 6** (`winget install JRSoftware.InnoSetup`) for packaging the `.exe` installer.

```powershell
git clone --recursive https://github.com/Paragon-Tweaks/moonlight-obs.git
cd moonlight-obs
```

### Unsigned Local Build & Installer

Double-click **`scripts\build-unsigned.bat`** in Windows Explorer or run in PowerShell:

```powershell
# Configure, build RelWithDebInfo, run all 6 automated test suites, and package dist\
.\scripts\build-release.ps1 -Unsigned -NoPublish -AllowDirty

# Fast local install of the built DLL straight into C:\ProgramData\obs-studio\plugins\moonlight-obs
.\scripts\install-local.ps1
```

### Signed Release & Publish

Official releases are Authenticode-signed locally using a Sectigo hardware code-signing token (`signtool.exe`), Inno Setup 6 (`ISCC.exe`), and GitHub CLI (`gh`).

- Double-click **`scripts\build-signed-local.bat`** to build, test, sign (`moonlight-obs.dll` + `MoonlightOBS-Setup-<ver>.exe`), and verify locally in `dist\` without publishing.
- Double-click **`scripts\build-and-release.bat`** (or run `.\scripts\build-release.ps1`) to build, test, sign, push `v<version>`, and create the GitHub Release with `MoonlightOBS-Setup-<version>.exe`, `moonlight-obs-<version>-windows-x64.zip`, and `SHA256SUMS.txt`.

### Continuous Integration

GitHub Actions ([`.github/workflows/release.yml`](.github/workflows/release.yml)) automatically builds the Windows x64 plugin and runs the full automated verification suite (`moonlight-obs-tests.exe` — identity, crypto, 5-stage loopback pairing/mTLS/cert-pinning, H.264/HEVC/AV1/Opus decoders, and updater semver/dismissal tests) on every push to `main` and pull request. Tag pushes (`v*`) do not overwrite signed releases; manual `workflow_dispatch` supports unsigned CI packaging.

---

## Acknowledgments

Moonlight OBS stands on the shoulders of great open-source projects:

- **[moonlight-common-c](https://github.com/moonlight-stream/moonlight-common-c)** & **[moonlight-qt](https://github.com/moonlight-stream/moonlight-qt)** (Moonlight Game Streaming Project)
- **[Sunshine](https://github.com/LizardByte/Sunshine)** (LizardByte)
- **[OBS Studio](https://github.com/obsproject/obs-studio)** & **`obs-plugintemplate`**
- **[DistroAV](https://github.com/DistroAV/DistroAV)** (inspiration for the OBS plugin installer UX)
- **[pugixml](https://github.com/zeux/pugixml)** (MIT) & **[mjansson/mdns](https://github.com/mjansson/mdns)** (Public Domain)

## License

Copyright (c) 2026 Tulantro LLC (Paragon Tweaks) - @TheTulantro @ParagonTweaks.

Licensed under the **GNU General Public License v3.0 or later** (`GPL-3.0-or-later`). See [LICENSE](LICENSE) for the full text.
