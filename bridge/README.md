# WiiTunarr PC bridge v1.6.0

Extract the entire Windows ZIP and start WiiTunarrTray.exe. Keep `_internal` next
to both EXEs. FFmpeg is required: use an existing FFmpeg installation on PATH,
place ffmpeg.exe beside the bridge, or run Get-FFmpeg.ps1 once. Python is not
required for the packaged build. The bridge discovers local Tunarr and saves its
address to bridge.ini; the Mobile tab displays this installation's address.

## Broadcast controls

The Broadcast tab supports a text bulletin and optional bordered right-hand image.
Image broadcast shows a full image, with Fit/Fill sizing. Broadcast sound offers
Silent, a quiet five-second attention tone, or a custom WAV/MP3/M4A/AAC/FLAC/OGG
clip up to 60 seconds / 8 MB. Default volume 20%, repeat off. Restore returns program
picture/audio. Preview stays private. Closing/minimizing the window uses the tray;
exit deliberately from the tray when you want playback/scheduling to stop.

For native Tunarr/Plex Live TV announcements, set Tunarr's FFmpeg executable to
TunarrRelaySound.exe in this folder. Put the real ffmpeg.exe alongside it or set
WIITUNARR_FFMPEG. Direct Plex library playback is unaffected. Newly opened streams
use the relay; existing streams can reconnect/change channel. No Tunarr restart
is required just to change that path. Use your normal Tunarr interface to restore
its previous FFmpeg path if you remove the relay.

The console/Android clients connect to your own bridge port 8099 over your LAN or
Tailscale. The announcement and marathon APIs reject public source addresses.
No passwords, pairing codes, developer addresses, Wi-Fi profiles or private keys
are embedded. Runtime settings and selected media are local; do not publish them.
Private LAN HTTP is unencrypted; Tailscale encrypts its remote transport. No router
port-forwarding is needed. Do not expose this private-network controller publicly.

Marathons are controlled from the Linux console's Scheduling tab. The scheduler
runs in the PC bridge and uses its existing connection—no additional listener or
Tailscale endpoint. Close-to-tray keeps it active. Jobs/backups persist beneath
LOCALAPPDATA/WiiTunarr/Marathons. Regular channel clocks are preserved; the scheduler
does not use Tunarr's problematic start-time PUT path or restart Tunarr.

Default Wii output remains 448x336, 29.97 fps, 1400k, with no added real-time throttle
on live input. The native relay avoids upscaling. Program audio remains audible
across HLS resolution transitions; broadcasts mute it and add only selected audio.

Build with Python3.10 and `build_bridge_exe.ps1`. Run unit tests with
`python -m unittest test_marathon test_mobile_api test_broadcast_audio test_image_broadcast`.
`test_show_transition_audio.py` is an isolated FFmpeg regression. Source is MIT;
third-party components retain their own licenses. See THIRD_PARTY.md.
