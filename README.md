# Moonlight OBS (`moonlight-obs`)

A native, **zero-window OBS Studio source plugin** for **Sunshine** / **Apollo** / GameStream — built to work just like **DistroAV (obs-ndi)**, except powered by upstream Moonlight (`moonlight-common-c`) and NVENC/GPU hardware encoding instead of CPU-heavy NDI.

No external Moonlight window to capture, no virtual audio cables, and automatic reconnect on reboot/DHCP changes.

---

## Why `moonlight-obs` for Dual-PC Streaming?

- **Minimal Gaming PC Overhead:** Sunshine captures via Windows DXGI Desktop Duplication directly in VRAM and encodes on dedicated NVENC/AMF/QSV silicon (~1–2% GPU, <1% CPU, 2–5 ms LAN latency).
- **Zero-Window Native OBS Source (Zero-Copy D3D11 GPU):** Add **`Moonlight Source`** directly to any OBS scene — hardware-decoded via D3D11VA and shared directly in GPU VRAM (`ID3D11VideoProcessor` -> `gs_texture_open_shared`) straight into OBS (supporting both SDR `NV12 -> BGRA8` and 10-bit HDR10 `P010 -> RGBA16F scRGB`) with zero PCIe CPU readback and an isolated mixer audio track.
- **Live Pipeline Latency Telemetry:** Source Properties displays exact real-time metrics (`total ms`, Sunshine `host encode ms`, `net ms`, `decode ms`, and ENet `RTT ms`) plus active decoder mode (`[D3D11VA Zero-Copy]`).
- **Dual-PC Smart Defaults:**
  - **Keep Audio Playing on Gaming PC (`localAudioPlayMode=1`)** is ON by default so you keep hearing your game in your headphones while OBS receives a clean audio feed.
  - **Safe Disconnect:** Hiding a source or closing OBS cleanly stops the stream (`RTSP TEARDOWN`) without killing your running game on the gaming PC.
  - **Direct Zero-Queue Rendering:** Renders the latest GPU frame on OBS's very next canvas tick with FFmpeg `AV_CODEC_FLAG_LOW_DELAY` + single-thread GPU decode.
- **Rock-Solid Connection Reliability:**
  - **Upstream Protocol Engine:** Links unmodified [`moonlight-common-c`](https://github.com/moonlight-stream/moonlight-common-c) (RTSP, RTP, Reed-Solomon FEC, custom ENet) as a git submodule.
  - **DHCP-Proof Discovery:** Built-in mDNS (`_nvstream._tcp.local.`) tracks your host PC by immutable UUID and updates cached IPs automatically when DHCP changes.
  - **Self-Contained Crypto/TLS:** Uses OBS's bundled MbedTLS 3.6.4 with mTLS client certificates and byte-exact server certificate pinning (no Qt TLS plugin dependency, no extra DLLs).
  - **Auto-Reconnect & Stall Watchdog:** Non-blocking background supervisor reconnects with exponential backoff, handles `/launch` vs `/resume` cleanly, and recovers from UAC/display stalls via `LiRequestIdrFrame()`.

---

## Quick Setup (Dual-PC Windows)

### 1. Install the Plugin
Copy the built `moonlight-obs` plugin folder into either:
- System-wide (same location as DistroAV): `C:\ProgramData\obs-studio\plugins\moonlight-obs\`
- Per-user (no admin required): `%APPDATA%\obs-studio\plugins\moonlight-obs\`

Folder layout:
```text
moonlight-obs/
├── bin/64bit/moonlight-obs.dll
└── data/locale/en-US.ini
```

### 2. Pair Your Gaming PC
1. Open OBS Studio -> **`Tools -> Moonlight Settings`**.
2. Select your gaming PC from the **Discovered PC (mDNS)** list (or type its LAN IP, e.g. `192.168.1.50`) and click **Pair**.
3. Open Sunshine's Web UI on your gaming PC (`https://<gaming-pc-ip>:47990/pin`), enter the 4-digit PIN shown by OBS, and name the client (e.g. `OBS Streaming PC`).
   - *Apollo users:* If this isn't the first paired client, grant **Launch Apps** permission to `OBS Streaming PC` in Apollo's Web UI.

### 3. Add the Source in OBS
1. In OBS **Sources**, click **`+` -> `Moonlight Source`**.
2. Select your paired **Host PC** and **Application** (`Desktop` is selected automatically).
3. Configure Resolution / FPS / Bitrate (100–200 Mbps HEVC or AV1 over Gigabit/2.5GbE Ethernet looks virtually lossless).

---

## Recommended Sunshine Settings (Gaming PC — Lowest Delay & Overhead)

On your gaming PC's Sunshine Web UI (`https://localhost:47990`):
- **Video -> Capture Method:** `Desktop Duplication API (DXGI)` (zero-copy VRAM capture).
- **NVIDIA NVENC Encoder:**
  - **Performance Preset:** `P1` (fastest) or `P4` (balanced quality/speed).
  - **Two-Pass Mode:** `Disabled` (lowest latency).
  - **Spatial AQ:** `Disabled` if maximizing competitive FPS.
- **Network:**
  - **FEC Percentage:** `0`–`5%` on wired Gigabit/2.5GbE LAN (reduces bandwidth & packetization overhead).
- **Audio/Video:**
  - Ensure **Virtual Sink / Audio** is configured to mirror or capture your primary game audio device (and leave **"Keep Audio Playing on Gaming PC"** checked in `Moonlight Source` properties).

---

## Building From Source (Windows x64 — OBS Studio 33.x)

### Prerequisites
- Visual Studio 2022 Build Tools (Desktop development with C++ + CMake)
- Git

### Configure & Build
```powershell
git submodule update --init --recursive
cmake --preset windows-x64
cmake --build --preset windows-x64 --parallel
```

The first configure automatically fetches matching `obs-deps` (`2026-10-23`, including MbedTLS 3.6.4, FFmpeg 8, Qt6, nlohmann-json) and builds `libobs` + `obs-frontend-api` from OBS 33.0.1 sources.

Output binary: `build_x64/rundir/RelWithDebInfo/moonlight-obs.dll`

### Run Automated Tests
```powershell
$env:PATH = "C:\Program Files\obs-studio\bin\64bit;$env:PATH"
.\build_x64\RelWithDebInfo\moonlight-obs-tests.exe
```

---

## License

Licensed under the **GNU General Public License v3.0 or later (`GPL-3.0-or-later`)** — see [LICENSE](LICENSE).

Upstream components:
- [`moonlight-common-c`](https://github.com/moonlight-stream/moonlight-common-c) — BSD-3-Clause
- [`obsproject/obs-studio`](https://github.com/obsproject/obs-studio) & [`obs-plugintemplate`](https://github.com/obsproject/obs-plugintemplate) — GPL-2.0-or-later
- [`moonlight-qt`](https://github.com/moonlight-stream/moonlight-qt) protocol & pairing reference — GPL-3.0-or-later
- [`pugixml`](https://github.com/zeux/pugixml) — MIT
- [`mjansson/mdns`](https://github.com/mjansson/mdns) — Public Domain
