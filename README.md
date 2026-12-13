# WiiTunarr

[Support on Ko-fi](https://ko-fi.com/aveycole) | [Buy Me a Coffee](https://buymeacoffee.com/aveycole)

**A 4:3 CRT Cable TV Guide & live channel streamer for the Nintendo Wii and [Tunarr](https://tunarr.com/).**

Turn a modded Nintendo Wii hooked up to a 4:3 CRT TV into a nostalgic 90s/2000s cable box for your Tunarr channels—complete with a scrolling Electronic Program Guide (EPG), live Picture-in-Picture (PiP) preview, `+`/`-` channel surfing, retro OSD info banner, and hardware-accelerated GX YUV video rendering.

---

## Full Windows bridge and broadcast console (v1.6.0)

The current Windows companion is **WiiTunarrTray.exe** in
**WiiTunarr-v1.6.0-Windows.zip**. Extract the whole folder; keep `_internal`
beside the executable. It includes text emergency bulletins, an optional bordered
image panel, image-only broadcasts, quiet/custom broadcast audio, volume/repeat,
tray operation, viewer status, mobile control and a PC-side marathon scheduler.
The compatible Wii SD/channel downloads remain v1.5.0.

- **Windows setup and broadcasting:** [bridge/README.md](bridge/README.md)
- **Android remote:** [mobile-android/README.md](mobile-android/README.md)
- **Dedicated Linux console, image browser and 191-font editor:** [console/README.md](console/README.md)

**Privacy:** Releases contain generic defaults, not the developer's network
addresses, Wi-Fi information, credentials or saved library configuration.
Each installation discovers/configures its own server. Configuration, presets,
marathon backups and selected media remain on that installation. Downloading the
app grants no access to the developer's network or Tailscale account. The console
ZIP is generic application code/assets, not a personalized Chromebook disk image;
no browser profiles, network profiles or SSH setup are shipped.

## Stream recovery (v1.4.1)

Both editions automatically retry failed streams with delays of 2, 4, 8, then
15 seconds. Channel controls stay responsive during recovery, and the retry
message counts down. Keep your existing `config.ini` when updating. Bridge
users should update both `WiiTunarrBridge.exe` and their Wii `boot.dol`.

This release also fixes stale queued tunes, socket double-close paths,
video-only startup and texture-allocation failure handling. Bridge fault
tests and native C tests pass; physical Wii recovery remains unverified.

## Features

- **Classic 90s/2000s Cable TV Guide UI** — 4:3 CRT overscan-safe layout, live ticking clock, scrolling EPG time-slot grid, "NOW" indicator bar, and seamless live PiP preview when toggling between Guide and Fullscreen.
- **Hardware GX YUV→RGB Pipeline** — 7-stage Wii GX TEV BT.601 shader renders planar YUV420p frames directly on the Wii GPU with zero CPU color conversion.
- **Direct 48 kHz Hardware Audio DMA** — Lock-free `AUDIO_InitDMA` playback clocked to the Wii's hardware 48 kHz DAC, with live `±50 ms` A/V sync trim (`Left`/`Right` in Fullscreen).
- **Zero-IP Auto-Discovery** — Both the PC companion bridge (auto-discovers Tunarr on `localhost` or LAN) and the Wii app (UDP LAN broadcast discovery) connect automatically without manual IP entry.
- **4:3 CRT Aspect Modes** — Toggle **`4:3 CROP`** (cleanly strips Tunarr's 16:9 pillarboxes so 4:3 cartoons/shows fill your CRT glass edge-to-edge), **`4:3 FIT`**, or **`4:3 STRETCH`** anytime with button `2`.
- **Two Editions Included**:
  - **Bridged (`wii/` + `bridge/`) — Recommended:** Keeps your main Tunarr HD/4K H.264/HEVC settings completely untouched for modern devices while streaming Wii-optimized MPEG-1/MP2 via `WiiTunarrBridge.exe`.
  - **Bridgeless (`direct/`) — Experimental:** Connects directly to Tunarr (`:8000`) over native MPEG-TS with `libmpeg2` (MPEG-2) + `libmad` (MP3/MP2) when Tunarr is configured with an SD `mpeg2video` + `mp3` transcode profile.

---

## Quick Start (Recommended Bridged Edition)

### 1. Download the Latest Release
Grab the prebuilt files from the [**Releases**](https://github.com/AveyCole/WiiTunarr/releases) page:
- [WiiTunarr-v1.5.0-Wii-SD.zip](https://github.com/AveyCole/WiiTunarr/releases/download/v1.5.0/WiiTunarr-v1.5.0-Wii-SD.zip) — extract `apps/wiitunarr/` to the root of your Wii SD card.
- [WiiTunarr_Channel_TUNR.wad](https://github.com/AveyCole/WiiTunarr/releases/download/v1.5.0/WiiTunarr_Channel_TUNR.wad) — *optional* Wii Menu channel (see [Wii Menu Channel](#wii-menu-channel)).
- `WiiTunarr-v1.6.0-Windows.zip` — extract the whole folder and run `WiiTunarrTray.exe`; FFmpeg setup is described in [bridge/README.md](bridge/README.md).

### 2. Start the Bridge on Your PC
Double-click **`WiiTunarrTray.exe`** from the extracted Windows folder:
- Automatically finds your Tunarr server on `localhost` or your local `/24` network and saves it to `bridge.ini`.
- Responds to automatic Wii LAN discovery pings on UDP port `8099`.
- *(Allow it through Windows Defender Firewall when prompted so your Wii can connect over Wi-Fi.)*
- Want to test before setting up Tunarr? Run `WiiTunarrBridge.exe --demo` for 8 simulated 90s cable channels!

### 3. Launch on Your Wii (or Dolphin)
- **Real Wii**: Open **The Homebrew Channel** → launch **WiiTunarr**. It automatically finds `WiiTunarrBridge.exe` on your LAN and loads your Tunarr guide!
- **Dolphin Emulator**: Open `boot.dol` directly — it defaults to `127.0.0.1:8099` and connects right away.

### Wii Menu Channel
`WiiTunarr_Channel_TUNR.wad` puts WiiTunarr on the Wii Menu as its own channel. The app is stored inside the channel, so it **runs with no SD card inserted**. Settings (bridge IP, aspect, resolution, A/V sync, last channel) are saved in the channel's own save data in Wii memory; if an SD card with an existing `config.ini` is inserted the first time, those settings are carried over.

Install it with a WAD manager that accepts homebrew WADs (for example YAWM ModMii Edition). To remove it, uninstall it from the WAD manager or delete the channel in **Wii Options → Data Management → Channels**.

---

## Controls

| Action | Wii Remote | Classic Controller | GameCube Controller |
|---|---|---|---|
| Browse channels / time slots | D-Pad | D-Pad | D-Pad |
| Watch channel / Fullscreen / Toggle OSD | `A` | `A` | `A` |
| Toggle Guide ↔ Fullscreen TV | `B` | `B` | `B` or `START` |
| Channel Surf Up / Down | `+` / `-` | `+` / `-` or `R` / `L` | `R` / `L` |
| Live A/V Sync Trim (`±50 ms`, Fullscreen) | `Left` / `Right` | `Left` / `Right` | `Left` / `Right` |
| Bridge Setup / Auto-Find / IP Editor | `1` | `X` | `X` |
| Cycle 4:3 Aspect (`CROP` / `FIT` / `STRETCH`) | `2` | `Y` | `Y` |
| Mute / Unmute Audio | — | `ZL` / `ZR` | `Z` |
| Exit to Homebrew Channel | `HOME` | `HOME` | `L + R + START` |

---

## Bridgeless Direct-to-Tunarr Edition (`direct/`)

Want to connect your Wii directly to Tunarr without running `WiiTunarrBridge.exe`? See [direct/README.md](direct/README.md) — extract `WiiTunarrDirect-v1.4.1-Wii-SD.zip` to your SD card, set your Tunarr Transcode Config to **`mpeg2video`** (`640×480` or `480×360`) + **`mp3`** audio, and point the app at your Tunarr IP on port `8000`.

---

## Building from Source

### Prerequisites
- [devkitPro](https://devkitpro.org/) with **devkitPPC** and **libogc**
- Python 3.10+ (and `pyinstaller` only if packaging `WiiTunarrBridge.exe`)

### Build Wii Homebrew (`boot.dol`)
On Windows PowerShell (with `C:\devkitPro`):
```powershell
# Bridged edition
powershell -ExecutionPolicy Bypass -File wii\build.ps1

# Bridgeless edition
powershell -ExecutionPolicy Bypass -File direct\build.ps1
```
Or with `make` (MSYS2 / Linux / macOS with `DEVKITPRO` & `DEVKITPPC` set):
```bash
cd wii && make
# or
cd direct && make
```

### Build the Wii Menu Channel (`WiiTunarr_Channel_TUNR.wad`)
Needs `pip install pycryptodome pillow`. Uses the [Nintendoesn't](https://github.com/AveyCole/Nintendoesnt) channel WAD as the template (NAND loader and banner layout):
```powershell
py channel\build_wad.py Nintendoesnt_Channel_NDNT.wad wii\boot.dol WiiTunarr_Channel_TUNR.wad
```

### Build Windows Bridge (`WiiTunarrBridge.exe`)
```powershell
powershell -ExecutionPolicy Bypass -File bridge\build_bridge_exe.ps1
```

---

## License & Credits
- WiiTunarr & Companion Bridge: [MIT License](LICENSE)
- MPEG-1/MP2 decoding in `wii/`: [PL_MPEG](https://github.com/phoboslab/pl_mpeg) (MIT)
- MPEG-2/MP3 decoding in `direct/`: `libmpeg2` (GPL-2.0) & `libmad` via `libogc` (GPL-2.0)

## Support
<p align="center">
  <img src="assets/cheddar-butt.jpg" width="260" alt="Gray and white cat yawning among dry oak leaves"><br>
  <em>Cheddar Butt</em>
</p>
<p align="center">
  <a href="https://ko-fi.com/aveycole">Support on Ko-fi</a> | <a href="https://buymeacoffee.com/aveycole">Buy Me a Coffee</a>
</p>
