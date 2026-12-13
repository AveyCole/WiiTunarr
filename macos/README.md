# macOS Broadcast Console

Native WebKit application controlling your existing PC bridge. Includes the centered cream/navy/teal console, Internet/image browser, Temporal Loom image effects, looping animated previews and broadcasts, duration controls, active broadcast monitor, sound, presets, editable projects, viewing status and one-off marathons. All processing, broadcast leases and timers remain on the PC.

Open Connection on first launch and enter your own PC bridge and Tunarr URLs. Use your Tailscale addresses away from home, with Tailscale connected on both machines. No account credentials, home addresses or pairing tokens are bundled. Settings and projects stay in ~/Library/Application Support/WiiTunarr Console. Browser sessions use the local WebKit data store.

Build on macOS with Python 3.12: `bash macos/build.sh`. The build includes the application icon, Python runtime, native WebKit bindings, Pillow, editor assets and 191 licensed offline fonts. Standard macOS WebKit is used; no separate browser is launched. The package is ad hoc signed, not Apple notarized. macOS may require approving the app in Privacy & Security. Builds run native WebKit smoke checks on Apple Silicon and Intel CI runners.

Broadcast duration is the PC override duration. The monitor shows committed PC overlay frames, not a capture of a Plex or Wii display; player buffers may add delay. Some effects are intentionally static. Use the moving FX preset to verify motion, then preview and broadcast. Image-only animation loops run at 10 fps; older live relay sessions receive compatibility frames at 5 fps until they reconnect.
