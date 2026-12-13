# Dedicated Linux broadcast console

A fullscreen GTK/WebKit controller for the PC bridge. Includes announcements,
image-only broadcasts, an Internet/image browser with image selection, presets,
viewer status, one-off show marathons and a canvas editor with 191 offline font
families, multiple movable text layers, outlines, shadows, rotation and undo.

Requires Python3, GTK3/PyGObject and WebKitGTK4.1. Ubuntu packages:
`python3-gi gir1.2-webkit2-4.1 python3-requests python3-pil`.

The release console ZIP includes the font assets and their OFL licenses.
For a source checkout, run `python3 build_fonts.py` to retrieve the pinned assets
from the Google Fonts repository. It checks each font against its Git blob hash.
Copy the application to `/opt/wiitunarr-controller`, run `server.py` as your normal
user, then run `console_app.py`. Use a desktop autostart entry for `launch.sh` if
you want fullscreen startup. This source does not format disks or flash firmware.

In Connection settings enter YOUR bridge and Tunarr addresses. The public defaults
are placeholders, not a preconfigured connection to anyone else's network.
Presets, editable projects and browser data stay under your local user account.
The top-right header shows this device's battery/charging state, date and live
local clock. Before using launch.sh directly, run `chmod +x launch.sh`.
Alt+F4 exits for maintenance; closing the console does not stop broadcasts or
queued marathons running on the PC bridge. Never store passwords in public source.

Scheduling is one-off, on existing manually programmed live channels. Choose a
show, season/episodes, order and local start time; preview the order and finish
before confirming. The PC bridge must remain running. Regular programming returns
to its original clock afterward. Overlapping jobs are rejected; late starts are
marked missed; outside lineup edits cause a restore-conflict rather than being
overwritten. Existing streams may need a reconnect at a programming boundary.
The original lineup is backed up locally on the PC. No files are downloaded or
replaced to create a marathon.
