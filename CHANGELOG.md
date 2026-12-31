# Changelog

All notable changes to **Moonlight OBS** are documented here.

## [0.3.3] - 2026-12-31

### Smoother video in OBS

- Fixed two Windows GPU Direct issues that could make video jump backwards in the OBS preview and on stream, even when the FPS reading looked normal. The decoder now delivers completed frames in order and waits for OBS to finish reading a texture before reusing it.
- Improved frame pacing in **Smooth (Buffered)** mode when several frames arrive together, including 120 FPS input on a 60 FPS OBS canvas.
- Fixed an initial FPS reading that could show about half the requested rate while the connection was starting.

### Checking a stream

Open **Moonlight Source → Refresh Live Stats** to see how often OBS repeated or skipped frames, how many out-of-order frames were rejected, and how long frames waited in the GPU queue. These counters are separate from the decoder FPS and connection delay estimate.

**To get the fix**, close OBS and update the plugin on the streaming PC. You can keep your existing pairing and Gaming PC Sender. On Windows, leave GPU hardware decoding enabled and start with **Smooth (Buffered)**.

[Full changelog](https://github.com/Paragon-Tweaks/moonlight-obs/compare/v0.3.2...v0.3.3)

---

## [0.3.2] - 2026-12-09

### Gaming PC Sender: Capture Monitor Selector & Sunshine Web UI Login Manager
- **Capture Monitor (Display) Selector:** Added a **Capture Monitor (Display)** dropdown inside **Moonlight OBS Sender -> Advanced...** (Windows & Linux) so you can choose which monitor Sunshine streams to OBS (for example, a secondary monitor running an OBS preview or overlays). On Windows, monitors are matched to Sunshine's persistent `{GUID}` device IDs (with `QueryDisplayConfig` / `\\.\DISPLAY#` fallback) and show model name, resolution, refresh rate, and display tag; on Linux, connected displays are enumerated from `/sys/class/drm` with EDID monitor names. Auto-Optimize preserves your selected monitor.
- **Sunshine Web UI Login Viewer & Password Manager:** Added a **Web UI Login** button right next to **Open Web UI** in **Moonlight OBS Sender** (Windows & Linux). View or copy your saved Sunshine username and password (masked by default so streamers never leak it on stream), or set a custom Sunshine username/password via `/api/password` while keeping Sender's encrypted credentials automatically in sync.
- **14-Language Localization:** Localized all 25 new Capture Monitor and Web UI Login strings across all 14 supported Sender languages.

### Portable OBS Studio (`--portable`) Support on Windows
- **Drag-and-Drop Portable ZIP Layout:** Restructured `moonlight-obs-0.3.2-windows-x64.zip` into the standard OBS Studio root layout (`obs-plugins\64bit\` + `data\obs-plugins\moonlight-obs\locale\`), so portable OBS (`--portable` / `portable_mode.txt`) users can extract straight into their OBS root folder (portable OBS ignores `C:\ProgramData\obs-studio\plugins\` by design).
- **Portable OBS Folder Picker in Windows Installer:** Added an **OBS Studio Install Location** step to `MoonlightOBS-Setup-0.3.2.exe` (Streaming PC / Both roles, localized across all 12 installer languages) with a **Portable OBS Studio folder** option, folder browser (auto-normalizes if `bin\64bit` is picked), `obs64.exe` validation, persistent upgrade memory, and `/PORTABLEOBS="D:\OBS-Portable"` CLI flag.

**Full Changelog**: https://github.com/Paragon-Tweaks/moonlight-obs/compare/v0.3.1...v0.3.2

---

## [0.3.1] - 2026-12-08

### Dual-NIC Stream IP Selection & Strict NIC Pinning
- **OBS Studio Stream IP Pinning (`Set Stream IP...`):** Added a **Set Stream IP...** button (and right-click context menu action) in **Tools -> Moonlight Settings** on Windows, Linux, and macOS so dual-NIC setups can pick any auto-discovered NIC IP of a paired Gaming PC or type a custom `IP` / `IP:port` (including direct-connect `169.254.x.x` Ethernet links).
- **Strict Mode & Instant Reconnect:** Added a **Strict: only use this IP (never fall back to another NIC)** option so stream traffic never silently falls back onto your primary internet NIC. Changing a host's Stream IP reconnects active OBS sources immediately and preserves all multi-NIC mDNS IPv4 addresses per Gaming PC (merging IPs only when TLS verification state matches).
- **Gaming PC Sender NIC Selector (Windows & Linux):** Added a **Network Interface (Stream IP)** dropdown under **Advanced...** in both the Windows Win32 and Linux Qt6 **Moonlight OBS Sender** apps, enumerating all active physical NICs (including secondary/no-gateway adapters and direct-cable `169.254.x.x` Ethernet links) while keeping Sunshine listening on all interfaces so loopback `127.0.0.1:47990` never breaks. Changing the NIC updates the displayed/copied IP immediately without restarting Sunshine.
- **14-Language Localization:** Localized all new OBS and Sender Stream IP controls and messages across all 14 supported languages.

### Arch Linux / CachyOS Native Support
- **Native Arch / CachyOS `PKGBUILD`:** Added `packaging/arch/PKGBUILD` (`cd packaging/arch && makepkg -si`) tested end-to-end on CachyOS with OBS Studio 33, GCC 16, Qt 6.12, FFmpeg 9, OpenSSL 4.1, and `cachyos/sunshine`.
- **Rolling-Distro Dependency Compatibility:** Updated `CMakeLists.txt` to detect `mbedtls3` alongside `mbedtls 4.x`, fixed OpenSSL 4.1 `const X509_PUBKEY *` and GCC 16 `-Werror=free-nonheap-object` compatibility in the Linux Sender, and updated `scripts/build-linux.sh` to auto-initialize git submodules and build portable bundles cleanly on non-Debian distros.

**Full Changelog**: https://github.com/Paragon-Tweaks/moonlight-obs/compare/v0.3.0...v0.3.1

---

## [0.3.0] - 2026-12-08

### Gaming PC Sender Auto-Updater & Low-Latency Tuning
- **Disabled `nvenc_realtime_hags` by Default (Windows NVIDIA):** Explicitly sets `nvenc_realtime_hags = disabled` in Sunshine so Sunshine never preempts the game's GPU queue on Windows 11 with HAGS enabled, protecting competitive gaming FPS and frame latency.
- **Automatic Tuning-Profile Re-Apply on Upgrade:** Added a per-platform config revision (`kCurrentConfigRevision = 2` on Windows, `1` on Linux) so upgrading Moonlight OBS Sender automatically re-applies updated recommended Sunshine defaults once, while skipping Sunshine restarts whenever the active config already matches.
- **Startup Update Check & One-Click Signed In-App Updater:** Added automatic startup update checks (configurable in Advanced Settings with persistent per-version skip) and a native dark Update Available dialog on both Windows and Linux. On Windows, both the Gaming PC Sender and OBS plugin share a hardened download pipeline using an exclusive random `%TEMP%` directory (restricted `SYSTEM` + `Administrators` DACL when elevated), `dwShareMode = 0` download lock, 256 MiB / exact `Content-Length` bounds, same-inode read-only handle verification via `WinVerifyTrust` (`WINTRUST_FILE_INFO.hFile`), and canonical `GetFinalPathNameByHandleW` launch.

### Universal macOS OBS Studio Plugin (Apple Silicon + Intel)
- **Universal macOS OBS Studio 31.1 / 32 / 33 Support (`moonlight-obs.plugin`):** Added native Universal (`arm64` + `x86_64`) macOS 12.0+ OBS Studio plugin with Apple **VideoToolbox** hardware decoding (H.264, HEVC 8/10-bit, AV1 with clean software fallback), dynamic FFmpeg 7 (`moonlight-dec-ff7.dylib` for OBS 31/32) and FFmpeg 8 (`moonlight-dec-ff8.dylib` for OBS 33) sidecar backends, Universal OBS `obs-deps` MbedTLS 3.6.4 (`@rpath`), POSIX multi-NIC mDNS discovery, `libcurl` update checking, `SO_NOSIGPIPE` socket protection, and all 14 languages.
- **macOS Packaging & CI:** Added `scripts/build-macos.sh` and `macos-15` GitHub Actions CI, verifying Universal `arm64 + x86_64` architectures, zero Homebrew/external dylib leaks via `otool -L`, and isolated FF7 + FF8 automated test runs before packaging `moonlight-obs-0.3.0-macos-universal.pkg` and portable `moonlight-obs-0.3.0-macos-universal.zip`.
- **Unified Multi-Platform Releases:** Updated `scripts/build-release.ps1` and `scripts/build-and-release.bat` to automatically fetch and SHA-256 verify Linux and macOS packages from the matching green GitHub Actions run when publishing a signed Windows release.

### Full Linux Support (OBS Studio Plugin + Gaming PC Sender)
- **Native Linux OBS Studio Plugin (`moonlight-obs.so`):** Full Linux x86_64 support for OBS Studio 31.1 / 32.x / 33.x using in-process system FFmpeg decoding (**VA-API** -> **NVDEC/CUDA** -> multi-threaded software fallback), OpenGL BGRA rendering, CPU black-bar/stretched-res auto-crop, POSIX `getifaddrs()` multi-NIC mDNS LAN discovery, `libcurl` HTTPS update checking, and MbedTLS 2.28 / 3.x dual compatibility.
- **Native Linux Gaming PC Companion App (`moonlight-obs-sender`):** Flat-dark Qt6 Gaming PC companion app matching the Windows Sender UI and security model: `/proc/net/tcp` socket-UID + canonical `/proc/<pid>/exe` loopback listener verification and SPKI SHA-256 TLS pinning to `~/.config/sunshine/credentials/cacert.pem` before sending Sunshine credentials, `libcurl` loopback HTTPS pairing/unpair/cancel and first-run password-claim API (`POST /api/password`, no CLI passwords), GET+merge+POST `/api/config` preservation, `systemd --user` unit enablement + double-forked detached launch, `/sys/class/drm` + `lspci` GPU detection, `~/.config/sunshine/sunshine.conf` NVENC/VA-API tuning with `origin_web_ui_allowed = pc`, and `0600`/`0700` symlink-safe credential storage.
- **Linux Packaging & CI:** Added `scripts/build-linux.sh` and Ubuntu 24.04 CI in `.github/workflows/release.yml`, producing Debian/Ubuntu `.deb` packages (`moonlight-obs` plugin + all 14 locales + `moonlight-obs-sender` + `.desktop` launcher + icon) and portable `.tar.gz` bundles with `install-user.sh` for Arch, Fedora, SteamOS, and other distros.

### 14-Language Localization (i18n)
- **OBS Studio Plugin & Moonlight OBS Sender (Windows & Linux):** Localized OBS source properties, host settings, pairing, and update dialogs plus the Windows and Linux **Moonlight OBS Sender** UI (including encoder preset labels/details and confirmation dialogs) into **14 native languages**: English (`en-US`), German (`de-DE`), Spanish (`es-ES`), French (`fr-FR`), Italian (`it-IT`), Brazilian Portuguese (`pt-BR`), Polish (`pl-PL`), Russian (`ru-RU`), Ukrainian (`uk-UA`), Turkish (`tr-TR`), Japanese (`ja-JP`), Korean (`ko-KR`), Simplified Chinese (`zh-CN`), and Traditional Chinese (`zh-TW`).
- **Automatic Locale Detection & Override:** OBS plugin follows OBS Studio's configured language automatically; Windows and Linux Sender auto-detect the OS display language and support `--lang=<code>` (e.g., `--lang=tr`, `--lang=de`, `--lang=zh-CN`).
- **Multilingual Windows Installer:** Added 12 native Inno Setup installer languages (`English`, `German`, `Spanish`, `French`, `Italian`, `Brazilian Portuguese`, `Polish`, `Russian`, `Ukrainian`, `Turkish`, `Japanese`, `Korean`) with translated role selection prompts while installing all 14 OBS plugin locale files.
- **Automated Locale Verification:** Added automated parity tests validating 100% key coverage across all 14 OBS `.ini` files and all 14 Sender string tables.

**Full Changelog**: https://github.com/Paragon-Tweaks/moonlight-obs/compare/v0.2.2...v0.3.0

---

## [0.2.2] - 2026-12-07

### In-App Auto-Updater Fix
- **Fixed One-Click Installer Download Redirects:** Fixed the OBS in-app updater falsely rejecting GitHub Releases download redirects (`release-assets.githubusercontent.com`) with `"Update download was redirected to an untrusted location"` when GitHub's signed Azure SAS query string contained `%2F` (`application%2Foctet-stream`). Encoded path-traversal checks (`%2e`, `%2f`, `%5c`) are now scoped strictly to the host and path portion before `?` / `#`, while full HTTPS host pinning, Authenticode verification (`CN=London Green`), and file-lock protection remain enforced.

**Full Changelog**: https://github.com/Paragon-Tweaks/moonlight-obs/compare/v0.2.1...v0.2.2

---

## [0.2.1] - 2026-12-07

### Pairing Reliability Improvements
- **Instant PIN Prompts on Unfocused Gaming PCs:** Fixed a 15-second background polling stall in **Moonlight OBS Sender** so the 4-digit PIN box pops up within ~1.5 seconds even when Sender is open behind a game or desktop (and polls every 4 seconds when minimized).
- **Newest Request Selection & Zombie PIN Cleanup:** Fixed **Moonlight OBS Sender** selecting the oldest stale pending pairing entry instead of the newest active request after a retry. Sender now refreshes `/api/pin` right before submitting your PIN (strictly matched by client IP so concurrent LAN pairings can never cross-submit) and automatically cleans up older stale same-IP entries on Pair and Cancel.
- **Clear HTTP 409 Duplicate-Session Recovery:** If a previous pairing dialog was closed in OBS while Sunshine still holds that session open (HTTP 409), OBS now shows clear guidance to click **Cancel** on the PIN prompt in **Moonlight OBS Sender** and click **Try Again**.
- **Faster Refused-Port Detection on Windows:** Fixed Windows Winsock `select()` missing `exceptfds` on non-blocking TCP connects and added a shared `addrinfo` deadline, so stopped/refused hosts fail fast with an accurate `Connection refused` message instead of stalling until timeout.
- **Stage 5 HTTPS Retry & Loopback Resilience:** Added bounded 3x retry (250 ms cancellable backoff with full pinned-cert enforcement) on Stage 5 HTTPS `pairchallenge`, single retry on Stage 0 `ConnectFailed`, WinHTTP keep-alive retry on Sunshine restarts (re-verifying the Sunshine service PID first), automatic one-time `sender.dat` reload on 401, and preserved green success feedback banners across post-action polls.

### Unpair & Installer UX Polish
- **Clear Unpair Ownership:** Kept the **Unpair** button on the Gaming PC (**Moonlight OBS Sender**, where Sunshine actually revokes paired clients) and replaced the misleading **Remove** button in OBS Settings with a **`How to unpair?`** hover tooltip. Once unpaired on the Gaming PC, OBS automatically moves that PC out of **Paired Gaming PCs** into **Discover & Pair New Gaming PC** as `Ready to Pair` (with a right-click **Forget Offline PC...** option for permanently retired offline PCs).
- **Installer Role Selection:** Defaulted fresh installs to **Streaming PC** and moved **Install both roles on this PC (for testing)** to a separate checkbox at the bottom of the role page (with `/ROLE=streaming|gaming|both` CLI support).
- **OBS Settings & Sender Polish:** Fixed the top Paired table not clearing when removing the last host, improved contrast for muted dark-theme labels in OBS Settings and Update dialogs, fixed clipped table headers, fixed Sender listbox selection tracking by UUID instead of list index, and added safe detached worker shutdown in Sender.

### Video Pacing & Reconnect Stability
- **Accurate Deferred D3D11 Zero-Copy Timestamps:** Deferred GPU frames now preserve their true blt-submit arrival time instead of getting stamped back-to-back with the next frame, keeping adaptive jitter estimation and FIFO pacing accurate.
- **Smoother Matched-FPS Cadence:** Added guarded single-frame-per-tick FIFO advancement when Gaming PC FPS matches OBS FPS to reduce boundary duplicate+drop micro-judder while keeping 120 / 144 / 240 FPS -> 60 FPS downsampling and Lowest Latency mode untouched.
- **Audio-Aware Stall Watchdog & Clean Pacing Resets:** Extended the video stall recycle timeout from 8 s to 25 s (with periodic 5 s IDR nudges) while real non-PLC audio packets are flowing so static desktops, UAC prompts, and loading screens do not trigger false reconnects, while dead links still recycle in 8 s. Also resets stale adaptive delay on reconnect, on CPU fallback, and flushes unlatched GPU FIFO slots on `DisconnectKeepLast`.

**Full Changelog**: https://github.com/Paragon-Tweaks/moonlight-obs/compare/v0.2.0...v0.2.1

---

## [0.2.0] - 2026-12-07

### Universal OBS Studio 31.1 / 32 / 33 Support
- Works out of the box on **OBS Studio 31.1, 32.x, and 33.x** from a single install by automatically loading the matching **FFmpeg 7** (OBS 31-32) or **FFmpeg 8** (OBS 33) decoder backend.
- Updating OBS later no longer breaks your Moonlight Source.

### New Gaming PC Companion App (`Moonlight OBS Sender`)
- **One Installer for Both PCs:** Run `MoonlightOBS-Setup-0.2.0.exe` on your **Gaming PC** to auto-install and tune Sunshine alongside the new flat-dark native **Moonlight OBS Sender** app (~700 KB, zero extra runtimes), or pick **Streaming PC** to install the universal OBS plugin.
- **No Browser Needed to Pair:** Displays your real Ethernet LAN IP and pops up a 4-digit PIN box as soon as OBS clicks Pair (no browser tabs, no SSL warnings, no manual Sunshine password setup).
- **Zero-FPS-Impact GPU Auto-Optimizer:** Automatically detects NVIDIA, AMD, and Intel GPUs, keeps CUDA/3D shaders untouched (Spatial AQ and Pre-Analysis off), and defaults to the slowest dedicated hardware encoder preset (**NVENC P7**, **AMD AMF Quality**, **Intel QuickSync Slow**) for maximum stream sharpness. Includes a custom preset dropdown under **Advanced...** (`Auto`, `P7` down to `P1` on NVIDIA, plus matching AMD/Intel presets) and automatic re-tuning if you ever swap GPUs.
- **One-Click Reset:** Added a **Reset Password & Config** button for Gaming PCs with forgotten Sunshine web passwords.

### Built-In Black Bars & Stretched Resolution Support
- Added **Black Bars / Stretched Res** under **Moonlight Source -> Video Settings** so stretched resolutions (`1440x1080`, `1720x1080`, `1280x960`, 16:10, etc.) no longer show baked-in black pillarboxes when stretching to fill OBS.
- Includes zero-stall GPU **Auto-Crop Black Bars (Match Active Video Size)**, **Auto-Crop & Stretch to Fill (Stretched Res)**, and instant **4:3**, **5:4**, and **16:10** crop/stretch presets (supports both SDR BGRA8 and HDR10 RGBA16F).

### Performance, Frame Pacing & Tear-Free GPU Pipeline
- Upgraded the D3D11 zero-copy path to a **reader-aware 8-slot ring buffer** with non-spinning GPU completion sync, eliminating screen tearing and stalls.
- Added an **adaptive 4-frame FIFO** paced on OBS's video tick with audio timestamp sync, plus true fractional framerate support (`59.94`, `119.88`, etc.).
- Added **GPU hardware decode capability gating** (automatically hides AV1 on Streaming PC GPUs without hardware AV1 decode and falls back cleanly for unsupported HEVC 10-bit profiles), faster corrupt-frame IDR recovery, live `[Host Encode Slow]` diagnostics, and Opus packet-loss silence concealment.
- Added automatic background discovery/polling backoff while streaming to keep idle CPU near zero.

### Networking & OBS Workflow Polish
- Added **Direct IP cross-subnet / VLAN** probing and pairing alongside auto-reloading LAN discovery tables.
- Right-click any **Moonlight Source** in OBS and click **Pair / Manage Gaming PC...** to open host settings directly.
- Added custom transparent multi-size **Moonlight OBS** app icons across the installer and Sender.

### Security Hardening
- **Pinned Sunshine Installer:** Downloads official Sunshine `v2026.914.233613` with strict SHA-256 verification before running.
- **Scoped Windows Firewall Rules:** Gaming PC rules are scoped strictly to `sunshine.exe` and private LAN ranges (`10/8`, `172.16/12`, `192.168/16`, `169.254/16`) across all network profiles (`profile=any`), keeping Public Ethernet adapters and cross-subnet/VLAN setups working while blocking public internet sources.
- **Loopback-Only Pairing & Hardened Credentials:** Explicitly sets `origin_pin_allowed = pc` (including on upgrades), protects `C:\ProgramData\MoonlightOBS` with locked-down ACLs + per-user DPAPI migration, uses junction-safe uninstall cleanup, verifies the local Sunshine service process before authenticating, and enforces pinned mutual-TLS certificate verification on OBS host updates.
- **Verified Auto-Updater & Hardened Binaries:** Auto-updater restricts downloads to official GitHub HTTPS release hosts, verifies Authenticode signatures (with chain revocation and exact publisher matching) under a file lock before launch, and builds all binaries with `/guard:cf`, `/CETCOMPAT`, and `/sdl`.

**Full Changelog**: https://github.com/Paragon-Tweaks/moonlight-obs/compare/v0.1.0...v0.2.0
