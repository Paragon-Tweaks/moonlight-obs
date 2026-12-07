<a href="https://paragontweaks.net"><img src="assets/banner.jpg" alt="Paragon Tweaks" width="100%" /></a>

> Built by **[Paragon Tweaks](https://paragontweaks.net)**. Want full-system FPS, latency, BIOS, and network tuning for your gaming and streaming PCs? Check out **[PTU (Paragon Tweaking Utility)](https://paragontweaks.net/utilities)** at https://paragontweaks.net/utilities.

# Moonlight OBS

[![Latest Release](https://img.shields.io/github/v/release/Paragon-Tweaks/moonlight-obs?style=flat-square&color=1f1f1f&labelColor=111111&label=Release&cacheSeconds=300)](https://github.com/Paragon-Tweaks/moonlight-obs/releases/latest)
[![License](https://img.shields.io/badge/License-GPLv3-1f1f1f?style=flat-square&labelColor=111111)](LICENSE)
![Platform](https://img.shields.io/badge/Platform-Windows%2010%20%2F%2011%20x64-1f1f1f?style=flat-square&labelColor=111111)
![OBS Studio](https://img.shields.io/badge/OBS%20Studio-33.0%2B-1f1f1f?style=flat-square&labelColor=111111)
![Binary Size](https://img.shields.io/badge/Plugin%20Size-1.3%20MB-1f1f1f?style=flat-square&labelColor=111111)

Stream your Gaming PC straight into OBS Studio on your Streaming PC over your local network with **~3 ms delay**, **no capture card**, **no NDI lag**, and **no extra windows to capture**. Built as a single ~1.3 MB native OBS plugin powered by Moonlight and Sunshine.

**[Download Latest Release (`MoonlightOBS-Setup-<version>.exe`)](https://github.com/Paragon-Tweaks/moonlight-obs/releases/latest)**

Standard Windows installer for OBS Studio (`C:\ProgramData\obs-studio\plugins\moonlight-obs`), just like DistroAV, with optional automatic Windows Firewall setup and built-in GitHub update alerts.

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

**Moonlight OBS** builds Moonlight directly into OBS as a native video and audio source. You do not need the Moonlight desktop app open at all.

| Method | Typical Delay | Extra Window? | Gaming PC Load | Capture Card Needed? |
| :--- | :--- | :--- | :--- | :--- |
| **Moonlight OBS** | **~3 to 5 ms** *(3.1 ms tested)* | **No** | **Minimal (GPU encoder)** | **No** |
| Moonlight Window Capture | ~15 to 25 ms | Yes | Minimal (GPU encoder) | No |
| DistroAV / NDI | ~30 to 60 ms | No | High CPU and bandwidth | No |
| Capture Card | ~15 to 40 ms | No | None (breaks VRR / DSC) | Yes ($150 to $400) |

---

## Key Features

- **No Extra Window**: Add **Moonlight Source** right inside OBS (`Sources -> + -> Moonlight Source`), just like a capture card. Video and game audio stay in sync on the same source.
- **Direct GPU Decoding**: Supports **AV1**, **HEVC (H.265)**, **H.264**, and **10-bit HDR** directly on your Streaming PC GPU with near-zero CPU usage.
- **Pair Once, Stay Paired**: Pair your Gaming PC one time with a 4-digit PIN. It stays saved across PC reboots and OBS restarts.
- **Automatic Local Network Discovery**: Finds your Gaming PC automatically on your LAN, follows IP changes if your router gives it a new address, and supports **Wake-on-LAN**.
- **Built-In Live Delay Readout**: See your live resolution, FPS, codec, total delay, and ping right inside the OBS source Properties.
- **Made for Dual-PC Gaming**:
  - **Keep Audio Playing on Gaming PC** is on by default, so your gaming headset never gets muted.
  - **Keep Games Running on Disconnect** is on by default, so closing OBS or switching scenes never closes your game.
  - **Auto-Reconnect** picks the stream right back up if your Gaming PC reboots or switches displays.
  - Supports **Stereo, 5.1, and 7.1** audio.
- **Clean GitHub Auto-Updater**:
  - Checks for updates once when OBS starts and shows a popup only when a newer version is out.
  - Click **Dismiss This Version** and it will never pop up for that version again on your PC until the next release comes out.
  - Includes a manual **Check for Updates** button and startup toggle in `Tools -> Moonlight Settings`.

---

## Quick Start (2-Minute Setup)

### 1. On Your Gaming PC
1. Install **[Sunshine](https://github.com/LizardByte/Sunshine/releases/latest)** (or **Apollo**).
2. Open the Sunshine Web UI (`https://localhost:47990`), create a login, and make sure **Desktop** is listed under Applications.
3. For the lowest delay:
   - Connect both PCs over wired Ethernet.
   - Use **AV1** (RTX 40/50, RX 7000/9000, Intel Arc) or **HEVC** in Sunshine.
   - If you use NVIDIA, set the Sunshine NVENC preset to **P1** (fastest).

### 2. On Your Streaming PC (OBS Studio)
1. Close OBS Studio and run **`MoonlightOBS-Setup-<version>.exe`**.
   - *(Portable zip users: extract `moonlight-obs-<version>-windows-x64.zip` into `C:\ProgramData\obs-studio\plugins\`.)*
2. Open **OBS Studio** (`33.0+`).
3. Go to **Tools -> Moonlight Settings**:
   - Select your Gaming PC from the discovered list (or type its IP) and click **Pair**.
   - Enter the 4-digit PIN shown in OBS into Sunshine's **PIN** tab (`https://<gaming-pc>:47990/pin`).
4. In OBS, click **Sources -> `+` -> Moonlight Source**:
   - Pick your paired **Host PC** and select **Desktop**.
   - Choose your **Resolution**, **FPS**, **Bitrate** (60 to 150 Mbps over Ethernet), and **Video Codec** (`AV1` or `HEVC`).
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
# Build, run automated tests, and package dist\MoonlightOBS-Setup-<version>.exe
.\scripts\build-release.ps1 -Unsigned -NoPublish -AllowDirty

# Install the built plugin DLL straight into C:\ProgramData\obs-studio\plugins\moonlight-obs
.\scripts\install-local.ps1
```

### Signed Release & Publish

Official releases are code-signed locally with a Sectigo USB token (`signtool.exe`), Inno Setup 6, and GitHub CLI (`gh`):

- **`scripts\build-signed-local.bat`**: Builds, tests, signs, and packages locally into `dist\` without publishing.
- **`scripts\build-and-release.bat`**: Builds, tests, signs, pushes the `v<version>` tag, and publishes the GitHub Release (`MoonlightOBS-Setup-<version>.exe`, portable `.zip`, and `SHA256SUMS.txt`).

GitHub Actions ([`.github/workflows/release.yml`](.github/workflows/release.yml)) automatically builds and runs the test suite on every push to `main` and pull request. Tag pushes do not overwrite signed releases.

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
