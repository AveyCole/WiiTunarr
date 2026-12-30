# WiiFlix 1.15.0 release candidate

Extract the Homebrew ZIP to the SD card. Existing WiiTunarr installations use
the same apps/wiitunarr folder. Keep your config.ini. Set the bridge address in
Settings and use the quick menu to switch between Live TV and On Demand.

## Bridge

Use the bridge in this source release. Live TV continues to use Tunarr.
On Demand is optional and uses the same bridge address and port for the catalog,
artwork, audio selection and playback. The On Demand backend binds to localhost
and is designed for Linux with local read access to the Plex library files.
Run both services on the same host or in the same network namespace.

Install the bridge dependencies and pyzmq. Install FFmpeg and ffprobe with MPEG-1,
MP2 and zmq filter support and make DejaVuSans-Bold.ttf available to Pillow.
Configure these environment variables before starting the On Demand service.

| Variable | Value |
| --- | --- |
| WIIFLIX_PLEX_TOKEN_FILE | Path to a private file containing your Plex token |
| WIIFLIX_PLEX_HOST | Plex host, defaults to 127.0.0.1 |
| WIIFLIX_PLEX_PORT | Plex port, defaults to 32400 |
| WIIFLIX_PLEX_MEDIA_PREFIX | Common path prefix Plex reports, defaults to /media |
| WIIFLIX_MEDIA_ROOT | Local root corresponding to that Plex prefix |
| WIIFLIX_LIBRARY_PORT | Optional localhost port, defaults to 8117 |

Start the library service with python3 bridge/ondemand.py. Set
WIIFLIX_LIBRARY_CLIENTS on the bridge to a comma-separated list of trusted Wii
or Dolphin IP addresses before starting the bridge. Set WIIFLIX_LIBRARY_PORT on
both processes if you override it. Keep the bridge on a trusted network or VPN,
since On Demand access uses the client IP allowlist. No Plex token belongs
on the SD card or in the release archive.

The release candidate includes only Live TV and On Demand sources in the Wii
application. A clean-console run with an independent Plex library is pending.

Build on Windows with devkitPro and wiiflix/build.ps1 -OutputDirectory <path>.
