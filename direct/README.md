# WiiTunarr Direct — Bridgeless 4:3 CRT Cable TV Guide for Nintendo Wii

Connect your Nintendo Wii **directly to Tunarr (`:8000`)** with **no PC bridge required**!

## How It Works
- Pulls channels (`GET /api/channels`) and streams XMLTV EPG (`GET /api/xmltv.xml`) directly from Tunarr in tiny 32 KB chunks (safe for Wii's 88 MB RAM).
- Tunes directly into Tunarr's MPEG-TS stream (`GET /stream/channels/<id>?mode=mpegts`).
- Demuxes 188-byte MPEG-TS natively on the Wii, decodes **MPEG-1 / MPEG-2 video** with **libmpeg2** + hardware **7-stage Wii GX TEV YUV→RGB** shaders, and decodes **MP1 / MP2 / MP3 audio** with **libmad** + **AESND**.

## Required Tunarr Transcode Config (for Bridgeless Mode)
In Tunarr Web UI → **Settings → Transcode Configs**, create or assign a Wii-friendly config to your channels:
- **Video Format**: `mpeg2video`
- **Resolution**: `640x480` or `480x360` (4:3 CRT sweet spot!)
- **Video Bitrate**: `1500`–`2500` kbps
- **Audio Format**: `mp3` (48 kHz stereo, 128 kbps)

*(If a channel is still set to H.264/HEVC or AAC, WiiTunarr Direct detects the PMT stream type and tells you on-screen!)*

## Deploying to Real Wii (Homebrew Channel)
Copy all 3 files from `WiiTunarrDirect\wii\` to your SD card:
```text
SD:\apps\wiitunarr_direct\boot.dol
SD:\apps\wiitunarr_direct\meta.xml
SD:\apps\wiitunarr_direct\icon.png
```
*(Optional)* Pre-configure your Tunarr LAN IP in `SD:\apps\wiitunarr_direct\config.ini`:
```ini
host=YOUR_TUNARR_IP
port=8000
aspect=fit
```

## Windows Firewall Tip (for Real Wii on LAN)
If Dolphin connects on `127.0.0.1` but your real Wii on Wi-Fi can't reach your PC, allow inbound TCP ports `8000` (Tunarr) and `8099` (Bridge) in Windows Firewall (run once in an **Admin PowerShell**):
```powershell
New-NetFirewallRule -DisplayName "Tunarr Direct (Wii)" -Direction Inbound -Protocol TCP -LocalPort 8000 -Action Allow
New-NetFirewallRule -DisplayName "WiiTunarr Bridge" -Direction Inbound -Protocol TCP -LocalPort 8099 -Action Allow
```
