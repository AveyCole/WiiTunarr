#!/bin/sh
export DISPLAY=${DISPLAY:-:0}
xset s off 2>/dev/null || true
xset -dpms 2>/dev/null || true
xset s noblank 2>/dev/null || true
python3 - <<'PY'
import time,urllib.request
for _ in range(60):
 try:
  urllib.request.urlopen('http://127.0.0.1:8766/settings',timeout=1);break
 except Exception:time.sleep(1)
PY
exec python3 /opt/wiitunarr-controller/console_app.py
