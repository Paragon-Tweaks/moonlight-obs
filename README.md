<a href="https://paragontweaks.net"><img src="assets/banner.jpg" alt="Paragon Tweaks" width="100%" /></a>

> Built by **[Paragon Tweaks](https://paragontweaks.net)**. Want full-system FPS, latency, BIOS, and network tuning for your gaming and streaming PCs? Check out **[PTU (Paragon Tweaking Utility)](https://paragontweaks.net/utilities)** at https://paragontweaks.net/utilities.

# Moonlight OBS

[![Latest Release](https://img.shields.io/github/v/release/Paragon-Tweaks/moonlight-obs?style=flat-square&color=1f1f1f&labelColor=111111&label=Release&cacheSeconds=300)](https://github.com/Paragon-Tweaks/moonlight-obs/releases/latest)
[![License](https://img.shields.io/badge/License-GPLv3-1f1f1f?style=flat-square&labelColor=111111)](LICENSE)
![Platform](https://img.shields.io/badge/Platform-Windows%2010%20%2F%2011%20x64-1f1f1f?style=flat-square&labelColor=111111)
![OBS Studio](https://img.shields.io/badge/OBS%20Studio-31.1%20%2F%2032%20%2F%2033-1f1f1f?style=flat-square&labelColor=111111)
![Plugin Size](https://img.shields.io/badge/Plugin%20Size-1.3%20MB-1f1f1f?style=flat-square&labelColor=111111)

Stream your Gaming PC straight into OBS Studio on your Streaming PC over your local network with **~3 ms delay**, **no capture card**, **no NDI lag**, and **no extra windows to capture**. One installer sets up both your **Gaming PC** and your **Streaming PC** in under 2 minutes.

**[Download Latest Release (`MoonlightOBS-Setup-<version>.exe`)](https://github.com/Paragon-Tweaks/moonlight-obs/releases/latest)**

One signed Windows installer for both PCs: pick **Gaming PC** to auto-install/tune Sunshine + the native **Moonlight OBS Sender** pairing app (no browser or SSL warnings needed), or **Streaming PC** to install the universal **OBS Studio 31.1 / 32 / 33** plugin.

<table>
  <tr>
    <td align="center" valign="top" width="52%">
      <img src="assets/screenshots/source-properties.png" alt="Moonlight Source Properties in OBS Studio showing 3.1 ms delay" width="100%" /><br />
      <sub><strong>OBS Source Properties &amp; Live 3.1 ms Delay Readout</strong></sub>
    </td>
    <td align="center" valign="top" width="48%">
      <img src="assets/screenshots/host-settings.png" alt="Moonlight OBS Settings for LAN discovery, pairing, and updates" width="100%" /><br />
      <sub><strong>One-Time LAN Discovery, Pairing &amp; Update Settings</strong></sub>
    </td>
  </tr>
</table>

---

## Why Use Moonlight OBS?

Most dual-PC streamers either buy a $200+ capture card (which often breaks G-Sync, FreeSync, or high-refresh DSC monitors), run NDI / DistroAV (heavy CPU usage and noticeable delay), or Window Capture a separate Moonlight window (extra frame delay and messy audio routing).

**Moonlight OBS** builds Moonlight directly into OBS as a native video and audio source, and ships with a dedicated Gaming PC pairing and auto-tuning app so you never have to touch Sunshine's web interface.

| Method | Typical Delay | Extra Window? | Gaming PC Load | Capture Card Needed? |
| :--- | :--- | :--- | :--- | :--- |
| **Moonlight OBS** | **~3 to 5 ms** *(3.1 ms tested)* | **No** | **Minimal (GPU encoder)** | **No** |
| Moonlight Window Capture | ~15 to 25 ms | Yes | Minimal (GPU encoder) | No |
| DistroAV / NDI | ~30 to 60 ms | No | High CPU and bandwidth | No |
| Capture Card | ~15 to 40 ms | No | None (breaks VRR / DSC) | Yes ($150 to $400) |

---

## Key Features

- **One Installer for Both PCs**: Run `MoonlightOBS-Setup.exe` on your **Gaming PC** and your **Streaming PC**. It installs the right tools, opens the right Windows Firewall ports on all network profiles, and starts everything automatically.
- **Universal OBS 31.1 / 32 / 33 Support**: Works out of the box on OBS Studio 31.1, 32.x, and 33.x, and automatically switches decoder backends when you update OBS later.
- **No Browser Needed to Pair**: **Moonlight OBS Sender** sits on your Gaming PC, shows your real Ethernet LAN IP, and pops up a 4-digit PIN box the instant OBS clicks Pair. Zero browser tabs, zero SSL warnings, zero Sunshine password setup. Works via auto-reloading LAN discovery or direct IP across different subnets and VLANs.
- **Continuous GPU Auto-Optimizer**: Automatically detects your Gaming PC GPU (NVIDIA, AMD, or Intel) and configures optimal dual-PC encoder settings with zero gaming FPS impact. If you later swap or upgrade your GPU (even switching NVIDIA to AMD), it automatically re-tunes Sunshine for the new card.
- **No Extra Window**: Add **Moonlight Source** right inside OBS (`Sources -> + -> Moonlight Source`), just like a capture card. Video and game audio stay in sync on the same source, and you can right-click the source directly to open **Pair / Manage Gaming PC**.
- **Tear-Free Direct GPU Decoding with AV1 Safety Guard**: Supports **AV1**, **HEVC (H.265)**, **H.264**, and **10-bit HDR** directly on OBS's exact GPU adapter using a synchronized 8-slot reader-aware zero-copy ring buffer, adaptive frame pacing, and HEVC/AV1 Reference Frame Invalidation (prevents tearing and packet-loss FPS drops), while automatically hiding AV1 on Streaming PC GPUs that cannot hardware-decode it.
- **Made for Dual-PC Gaming**:
  - **Built-In Black-Bar Crop & Stretched Res**: Automatically detects and crops pillarbox or letterbox black bars on the GPU (or use instant 4:3, 5:4, and 16:10 presets) so stretched resolutions fill your OBS canvas cleanly without baked-in black borders.
  - **Keep Audio Playing on Gaming PC** is on by default, so your gaming headset never gets muted.
  - **Keep Games Running on Disconnect** is on by default, so closing OBS or switching scenes never closes your game.
  - **Input Disabled by Default**: Keyboard, mouse, and virtual controller input are turned off on the host so OBS can never interfere with your game.
  - **Auto-Reconnect** picks the stream right back up if your Gaming PC reboots or switches displays.
  - Supports **Stereo, 5.1, and 7.1** audio.
- **Clean GitHub Auto-Updater**:
  - Checks for updates once when OBS starts and shows a popup only when a newer version is out.
  - Click **Dismiss This Version** and it will never pop up for that version again on your PC until the next release comes out.
  - Includes a manual **Check for Updates** button and startup toggle in `Tools -> Moonlight Settings`.

---

## Quick Start (2-Minute Setup)

### 1. On Your Gaming PC
1. Run **`MoonlightOBS-Setup-<version>.exe`** and select **Gaming PC**.
2. The installer automatically downloads/configures Sunshine as a background service, opens Windows Firewall ports, optimizes your GPU encoder settings, and launches **Moonlight OBS Sender**.
3. Leave **Moonlight OBS Sender** open (it shows your Gaming PC's LAN IP and waits for OBS).

### 2. On Your Streaming PC (OBS Studio)
1. Close OBS Studio, run **`MoonlightOBS-Setup-<version>.exe`**, and select **Streaming PC**.
   - *(Portable zip users: extract `moonlight-obs-<version>-windows-x64.zip` into `C:\ProgramData\obs-studio\plugins\`.)*
2. Open **OBS Studio** (`31.1+`, `32.x`, or `33.x`).
3. Go to **Tools -> Moonlight Settings** (or add a **Moonlight Source** and right-click it -> **Pair / Manage Gaming PC**), wait for your Gaming PC to appear automatically (or type its direct IP shown in Moonlight OBS Sender if on a different subnet), and click **Pair**.
4. Type the 4-digit PIN shown in OBS into **Moonlight OBS Sender** on your Gaming PC and click **Pair Now**.
5. In OBS, click **Sources -> `+` -> Moonlight Source**:
   - Pick your paired **Host PC** and select **Desktop**.
   - Choose your **Resolution**, **FPS**, **Bitrate** (60 to 150 Mbps over wired Ethernet), and **Video Codec** (`Auto` or `AV1` / `HEVC`).
   - Click **OK**. Your Gaming PC video and audio will appear immediately.

---

## Building from Source & Releasing

Requires **Visual Studio 2022 C++ Build Tools** (CMake 3.28+, Windows 10/11 SDK) and **Inno Setup 6** (`winget install JRSoftware.InnoSetup`) to build the `.exe` installer.

```powershell
git clone --recursive https://github.com/Paragon-Tweaks/moonlight-obs.git
cd moonlight-obs
```

### Local Test Build & Installer

Double-click **`scripts\build-unsigned.bat`** or run in PowerShell:

```powershell
# Build universal OBS 31/32/33 plugin + Gaming PC Sender, run FF7 & FF8 tests, and package dist\
.\scripts\build-release.ps1 -Unsigned -NoPublish -AllowDirty

# Install the built universal plugin DLLs straight into C:\ProgramData\obs-studio\plugins\moonlight-obs
.\scripts\install-local.ps1
```

### Signed Release & Publish

Official releases are code-signed locally with a Sectigo USB token (`signtool.exe`), Inno Setup 6, and GitHub CLI (`gh`):

- **`scripts\build-signed-local.bat`**: Builds, tests (FFmpeg 7 + FFmpeg 8), signs all binaries and the installer, and packages locally into `dist\` without publishing.
- **`scripts\build-and-release.bat`**: Builds, tests, signs, pushes the `v<version>` tag, and publishes the GitHub Release (`MoonlightOBS-Setup-<version>.exe`, portable `.zip`, and `SHA256SUMS.txt`).

GitHub Actions ([`.github/workflows/release.yml`](.github/workflows/release.yml)) automatically builds and runs the full test suite against both FFmpeg 7 (OBS 31.1/32) and FFmpeg 8 (OBS 33) on every push to `main` and pull request. Tag pushes do not overwrite signed releases.

---

## Credits

Moonlight OBS is built on open-source work from:

- **[moonlight-common-c](https://github.com/moonlight-stream/moonlight-common-c)** and **[moonlight-qt](https://github.com/moonlight-stream/moonlight-qt)** (Moonlight Game Streaming Project)
- **[Sunshine](https://github.com/LizardByte/Sunshine)** (LizardByte)
- **[OBS Studio](https://github.com/obsproject/obs-studio)** and **`obs-plugintemplate`**
- **[DistroAV](https://github.com/DistroAV/DistroAV)**
- **[pugixml](https://github.com/zeux/pugixml)** and **[mjansson/mdns](https://github.com/mjansson/mdns)**

## License

Copyright (c) 2026 Tulantro LLC (Paragon Tweaks) - @TheTulantro @ParagonTweaks.

Licensed under the **GNU General Public License v3.0 or later** (`GPL-3.0-or-later`). See [LICENSE](LICENSE) for the full text.
