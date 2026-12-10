#!/usr/bin/env python3
"""
WiiTunarr Companion Bridge
--------------------------
Lightweight HTTP bridge that connects a Nintendo Wii (4:3 CRT homebrew client)
to a Tunarr server without altering Tunarr's HD transcoding configuration.

Features:
- Fetches channels, M3U stream URLs, and XMLTV EPG from Tunarr
- Serves a compact, Wii-RAM-friendly TSV/JSON guide (/api/guide.tsv, /api/guide.json)
- Transcodes any Tunarr channel on-the-fly via FFmpeg into Wii-optimized
  4:3 MPEG-1 video + MP2 stereo audio over plain HTTP MPEG-PS (/stream/<id>.mpg)
- Includes --demo mode with 8 simulated 90s cable channels & live FFmpeg test streams
  for instant testing in Dolphin or on a real Wii before connecting Tunarr.
"""

from __future__ import annotations

import argparse
import concurrent.futures
from collections import deque
import configparser
import datetime
import ipaddress
import json
import os
import re
import shutil
import signal
import socket
import subprocess
import sys
import threading
import time
import unicodedata
import urllib.error
import urllib.parse
import urllib.request
import xml.etree.ElementTree as ET
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from typing import Any, Dict, List, Optional, Tuple


# ---------------------------------------------------------------------------
# Helpers
# ---------------------------------------------------------------------------

def local_tz_offset_seconds() -> int:
    now = datetime.datetime.now().astimezone()
    off = now.utcoffset()
    return int(off.total_seconds()) if off else 0


def sanitize_ascii(text: Optional[str], max_len: int = 120) -> str:
    if not text:
        return ""
    replacements = {
        "\u2018": "'", "\u2019": "'", "\u201c": '"', "\u201d": '"',
        "\u2013": "-", "\u2014": "-", "\u2026": "...", "\u00a0": " ",
        "\t": " ", "\r": " ", "\n": " ",
    }
    for k, v in replacements.items():
        text = text.replace(k, v)
    text = unicodedata.normalize("NFKD", text).encode("ascii", "ignore").decode("ascii")
    text = " ".join(text.split())
    if len(text) > max_len:
        text = text[: max_len - 3].rstrip() + "..."
    return text


def parse_xmltv_time(ts: str) -> Optional[int]:
    """Parse XMLTV timestamp like '20261209183000 -0600' or '20261209183000'."""
    if not ts:
        return None
    ts = ts.strip()
    m = re.fullmatch(r"(\d{14})(?:\s*([+-]\d{4}))?", ts)
    if not m:
        return None
    dt_str, tz_str = m.group(1), m.group(2)
    try:
        dt = datetime.datetime.strptime(dt_str, "%Y%m%d%H%M%S")
    except ValueError:
        return None
    if tz_str:
        sign = 1 if tz_str[0] == "+" else -1
        hh = int(tz_str[1:3])
        mm = int(tz_str[3:5])
        if hh > 23 or mm > 59:
            return None
        tz = datetime.timezone(datetime.timedelta(seconds=sign * (hh * 3600 + mm * 60)))
        dt = dt.replace(tzinfo=tz)
        return int(dt.timestamp())
    return int(dt.replace(tzinfo=datetime.timezone.utc).timestamp())


def get_local_lan_ip() -> str:
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("8.8.8.8", 80))
        return s.getsockname()[0]
    except OSError:
        return "127.0.0.1"
    finally:
        s.close()


def app_dir() -> str:
    if getattr(sys, "frozen", False):
        return os.path.dirname(os.path.abspath(sys.executable))
    return os.path.dirname(os.path.abspath(__file__))


def resolve_ffmpeg_bin(requested: str) -> Optional[str]:
    """Check explicit path, then ffmpeg.exe next to the bridge EXE, then system PATH."""
    if requested and requested != "ffmpeg":
        if os.path.isfile(requested):
            return requested
        found = shutil.which(requested)
        if found:
            return found

    for name in ("ffmpeg.exe", "ffmpeg"):
        local_path = os.path.join(app_dir(), name)
        if os.path.isfile(local_path):
            return local_path

    return shutil.which(requested or "ffmpeg")


def bridge_ini_path() -> str:
    return os.path.join(app_dir(), "bridge.ini")


def load_saved_tunarr_url() -> Optional[str]:
    p = bridge_ini_path()
    if not os.path.exists(p):
        return None
    cp = configparser.ConfigParser()
    try:
        cp.read(p, encoding="utf-8")
        url = cp.get("tunarr", "url", fallback="").strip()
        return url or None
    except Exception:
        return None


def save_tunarr_url(url: str) -> None:
    p = bridge_ini_path()
    cp = configparser.ConfigParser()
    if os.path.exists(p):
        try:
            cp.read(p, encoding="utf-8")
        except Exception:
            pass
    if not cp.has_section("tunarr"):
        cp.add_section("tunarr")
    cp.set("tunarr", "url", url.rstrip("/"))
    try:
        with open(p, "w", encoding="utf-8") as f:
            cp.write(f)
    except Exception:
        pass


def probe_tunarr_url(url: str, timeout: float = 0.6) -> bool:
    """Return True if url responds like a Tunarr server (/api/channels returns JSON)."""
    base = url.rstrip("/")
    parsed = urllib.parse.urlparse(base)
    host = parsed.hostname
    port = parsed.port or (443 if parsed.scheme == "https" else 80)
    if not host:
        return False
    # Fast TCP pre-check so dead IPs fail immediately
    try:
        with socket.create_connection((host, port), timeout=min(timeout, 0.25)):
            pass
    except OSError:
        return False
    try:
        req = urllib.request.Request(f"{base}/api/channels", headers={"User-Agent": "WiiTunarrBridge/1.0"})
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            if resp.status != 200:
                return False
            data = json.loads(resp.read(65536).decode("utf-8", errors="ignore"))
            return isinstance(data, (list, dict))
    except Exception:
        return False


def discover_tunarr(preferred_url: Optional[str] = None, scan_lan: bool = True) -> Optional[str]:
    """Automatically locate a Tunarr server: explicit -> bridge.ini -> localhost -> LAN /24 scan."""
    candidates: List[str] = []
    if preferred_url:
        candidates.append(preferred_url.rstrip("/"))
    saved = load_saved_tunarr_url()
    if saved and saved not in candidates:
        candidates.append(saved)
    for local_url in ("http://127.0.0.1:8000", "http://127.0.0.1:8001", "http://tunarr.local:8000"):
        if local_url not in candidates:
            candidates.append(local_url)

    for url in candidates:
        if probe_tunarr_url(url, timeout=0.8):
            print(f"[discover] Connected to Tunarr at {url}", flush=True)
            save_tunarr_url(url)
            return url

    if not scan_lan:
        return None

    lan_ip = get_local_lan_ip()
    if lan_ip.startswith("127."):
        return None

    try:
        net = ipaddress.ip_network(f"{lan_ip}/24", strict=False)
    except ValueError:
        return None

    print(f"[discover] Scanning LAN {net} on port 8000 for Tunarr...", flush=True)
    lan_urls = [f"http://{host}:8000" for host in net.hosts()]

    found: Optional[str] = None
    with concurrent.futures.ThreadPoolExecutor(max_workers=64) as ex:
        fut_map = {ex.submit(probe_tunarr_url, u, 0.5): u for u in lan_urls}
        for fut in concurrent.futures.as_completed(fut_map):
            u = fut_map[fut]
            try:
                if fut.result():
                    found = u
                    break
            except Exception:
                pass

    if found:
        print(f"[discover] Auto-discovered Tunarr on LAN: {found}", flush=True)
        save_tunarr_url(found)
    return found


def start_udp_beacon(http_port: int, stop_event: threading.Event) -> None:
    """Reply to Wii LAN UDP discovery broadcasts on UDP port `http_port`."""
    def _run() -> None:
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        try:
            sock.bind(("0.0.0.0", http_port))
            sock.settimeout(1.0)
        except OSError:
            sock.close()
            return
        while not stop_event.is_set():
            try:
                data, addr = sock.recvfrom(256)
                if data.startswith(b"WIITUNARR_DISCOVER"):
                    reply = f"WIITUNARR_BRIDGE\t{http_port}\n".encode("ascii")
                    sock.sendto(reply, addr)
            except socket.timeout:
                continue
            except OSError:
                break
        sock.close()

    threading.Thread(target=_run, daemon=True).start()


# ---------------------------------------------------------------------------
# Tunarr + Demo Guide Backend
# ---------------------------------------------------------------------------

DEMO_CHANNELS = [
    {
        "id": "demo-2",
        "number": 2,
        "name": "RETRO CINEMA",
        "group": "Movies",
        "video_filter": "testsrc2=size={w}x{h}:rate={fps}",
        "audio_filter": "sine=frequency=261.63:sample_rate=48000,volume=0.08",
        "shows": [
            ("Neon Midnight (1987)", "Sci-Fi Noir", "A rogue detective tracks a stolen synth core across a rain-soaked metropolis."),
            ("Laser Highway (1984)", "Action Classic", "Two courier drivers race across the desert with a top-secret VHS tape."),
            ("Starship Horizon (1991)", "Space Adventure", "The crew of the Horizon investigates an abandoned relay station."),
            ("CRT Dreams (1989)", "Documentary", "Inside the golden era of late-night analog television broadcasts."),
        ],
    },
    {
        "id": "demo-4",
        "number": 4,
        "name": "TOON ZONE",
        "group": "Animation",
        "video_filter": "mandelbrot=size={w}x{h}:rate={fps}",
        "audio_filter": "sine=frequency=329.63:sample_rate=48000,volume=0.08",
        "shows": [
            ("Captain Pixel", "S2E04 - The Glitch", "Captain Pixel and Byte must reboot the arcade mainframe before midnight."),
            ("Turbo Cats", "S1E12 - Alley Race", "The rooftop grand prix heats up with a mysterious masked racer."),
            ("Astro Squad 99", "S3E01 - Moon Base", "New cadets arrive at Lunar Station Alpha for their first mission."),
            ("Mecha Dino Force", "S1E08 - Volcano", "The team combines their zords to stop an erupting megavolcano."),
        ],
    },
    {
        "id": "demo-7",
        "number": 7,
        "name": "SCI-FI LATE",
        "group": "Sci-Fi",
        "video_filter": "life=size={w}x{h}:rate={fps}:mold=10",
        "audio_filter": "sine=frequency=220.00:sample_rate=48000,volume=0.08",
        "shows": [
            ("Outer Signal", "S4E09 - Frequency", "A ham radio operator picks up a broadcast from ten years in the future."),
            ("Quantum Alley", "S2E15 - Static", "Every television on Elm Street begins airing the same lost episode."),
            ("Deep Orbit", "S1E03 - Drift", "A salvage tug encounters a derelict probe sending prime numbers."),
            ("Chrono Desk", "S5E11 - Loop", "An archivist discovers a tape that rewrites yesterday's news."),
        ],
    },
    {
        "id": "demo-11",
        "number": 11,
        "name": "ARCADE TV",
        "group": "Gaming",
        "video_filter": "rgbtestsrc=size={w}x{h}:rate={fps}",
        "audio_filter": "sine=frequency=392.00:sample_rate=48000,volume=0.08",
        "shows": [
            ("16-Bit Showdown", "Live Tournament", "High-score battles on classic arcade cabinets from the 1990s."),
            ("Cheat Code Corner", "Secrets & Warp Zones", "Hidden levels, sound tests, and developer rooms uncovered."),
            ("Speedrun Showcase", "Any% Marathon", "Sub-20 minute runs with live commentary and frame-perfect tricks."),
            ("Console Wars 1994", "Retrospective", "A deep dive into cartridge vs CD-ROM hardware battles."),
        ],
    },
    {
        "id": "demo-13",
        "number": 13,
        "name": "90S SITCOMS",
        "group": "Comedy",
        "video_filter": "smptebars=size={w}x{h}:rate={fps}",
        "audio_filter": "sine=frequency=293.66:sample_rate=48000,volume=0.08",
        "shows": [
            ("Apartment 4B", "The New Couch", "Moving a vintage sofa up four flights of stairs goes terribly wrong."),
            ("Coffee Shop Regulars", "Decaf Disaster", "A mix-up with espresso beans keeps the whole neighborhood awake."),
            ("Suburban Dad", "The VCR Clock", "Determining once and for all how to stop the VCR from blinking 12:00."),
            ("Video Store Clerks", "Be Kind Rewind", "Hunting down the last unreturned copy of Friday night's biggest hit."),
        ],
    },
    {
        "id": "demo-24",
        "number": 24,
        "name": "SYNTHWAVE TV",
        "group": "Music",
        "video_filter": "gradients=size={w}x{h}:rate={fps}:speed=0.04",
        "audio_filter": "sine=frequency=440.00:sample_rate=48000,volume=0.08",
        "shows": [
            ("Midnight Drive Mix", "Non-Stop Videos", "Analog synth grooves and neon skyline visuals all evening."),
            ("120 Minutes Alternative", "Indie Classics", "Rare late-night music videos and studio interviews."),
            ("Chiptune Sessions", "Live Set", "Tracker modules and FM synth performances on vintage hardware."),
            ("After Hours Ambient", "Late Night", "Lo-fi tape loops and CRT visualizers until sunrise."),
        ],
    },
    {
        "id": "demo-42",
        "number": 42,
        "name": "TECH ARCHIVE",
        "group": "Documentary",
        "video_filter": "allyuv=rate={fps},scale={w}:{h}",
        "audio_filter": "sine=frequency=349.23:sample_rate=48000,volume=0.08",
        "shows": [
            ("Computer Chronicles", "Home Networking", "Connecting personal computers over Ethernet and 802.11 wireless."),
            ("Inside Silicon", "PowerPC Architecture", "How RISC processors powered consoles and workstations."),
            ("Broadcast Engineering", "NTSC 480i Explained", "Scanlines, phosphor glow, and composite video signals."),
            ("Homebrew Heroes", "Community Dev", "Developers building modern apps for classic living-room consoles."),
        ],
    },
    {
        "id": "demo-99",
        "number": 99,
        "name": "TEST PATTERN",
        "group": "Utility",
        "video_filter": "smptehdbars=size={w}x{h}:rate={fps}",
        "audio_filter": "sine=frequency=1000:sample_rate=48000,volume=0.05",
        "shows": [
            ("SMPTE Calibration Bars", "4:3 Overscan Test", "Standard color bars and 1 kHz reference tone for CRT alignment."),
            ("Broadcast Sign-Off", "Technical Check", "Verifying MPEG-1 video decode, GX YUV shaders, and 48 kHz AESND audio."),
            ("SMPTE Calibration Bars", "4:3 Overscan Test", "Standard color bars and 1 kHz reference tone for CRT alignment."),
            ("Broadcast Sign-Off", "Technical Check", "Verifying MPEG-1 video decode, GX YUV shaders, and 48 kHz AESND audio."),
        ],
    },
]


class TunarrClient:
    def __init__(self, base_url: str, demo: bool = False, cache_ttl: float = 25.0, scan_lan: bool = True):
        self.base_url = base_url.rstrip("/")
        self.demo = demo
        self.scan_lan = scan_lan
        self.cache_ttl = cache_ttl
        self._lock = threading.Lock()
        self._cached_at = 0.0
        self._cached_guide: Optional[Dict[str, Any]] = None
        self._stream_urls: Dict[str, str] = {}

    def _http_get(self, path: str, timeout: float = 8.0) -> bytes:
        url = f"{self.base_url}{path}"
        req = urllib.request.Request(url, headers={"User-Agent": "WiiTunarrBridge/1.0"})
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            return resp.read()

    def _rewrite_host_if_needed(self, stream_url: str) -> str:
        """If Tunarr's M3U advertises localhost/127.0.0.1, rewrite to our configured base_url host."""
        parsed_stream = urllib.parse.urlparse(stream_url)
        parsed_base = urllib.parse.urlparse(self.base_url)
        if not parsed_stream.scheme:
            return urllib.parse.urljoin(self.base_url + "/", stream_url.lstrip("/"))
        if parsed_stream.hostname in ("localhost", "127.0.0.1", "0.0.0.0") and parsed_base.hostname not in ("localhost", "127.0.0.1"):
            return urllib.parse.urlunparse((
                parsed_base.scheme,
                parsed_base.netloc,
                parsed_stream.path,
                parsed_stream.params,
                parsed_stream.query,
                parsed_stream.fragment,
            ))
        return stream_url

    def _fetch_m3u_map(self) -> Dict[str, str]:
        """Parse Tunarr M3U to get exact stream URLs keyed by channel id and channel number."""
        raw = None
        for path in ("/api/channels.m3u", "/api/channels/m3u"):
            try:
                raw = self._http_get(path, timeout=6.0).decode("utf-8", errors="replace")
                if "#EXTM3U" in raw:
                    break
            except Exception:
                continue
        if not raw:
            return {}

        mapping: Dict[str, str] = {}
        last_meta: Dict[str, str] = {}
        for line in raw.splitlines():
            line = line.strip()
            if not line:
                continue
            if line.startswith("#EXTINF:"):
                last_meta = {}
                for attr in ("channel-id", "tvg-id", "tvg-chno", "CUID"):
                    m = re.search(rf'{re.escape(attr)}="([^"]*)"', line)
                    if m:
                        last_meta[attr] = m.group(1)
            elif not line.startswith("#"):
                url = self._rewrite_host_if_needed(line)
                for key in ("channel-id", "tvg-id", "CUID", "tvg-chno"):
                    val = last_meta.get(key)
                    if val:
                        mapping[val] = url
                # Also extract id from /stream/channels/<id>
                m = re.search(r"/stream/channels/([^/?#.]+)", line)
                if m:
                    mapping[m.group(1)] = url
                last_meta = {}
        return mapping

    def _build_demo_guide(self) -> Dict[str, Any]:
        now = int(time.time())
        # Anchor grid to the start of the current 30-minute block
        slot_start = now - (now % 1800) - 1800
        channels = []
        programs: Dict[str, List[Dict[str, Any]]] = {}

        for idx, ch in enumerate(DEMO_CHANNELS):
            cid = ch["id"]
            channels.append({
                "id": cid,
                "number": ch["number"],
                "name": sanitize_ascii(ch["name"], 24),
                "group": sanitize_ascii(ch["group"], 18),
            })
            ch_progs = []
            t = slot_start
            # Generate 5 hours of varied 30/60-min blocks
            for slot in range(10):
                title, subtitle, desc = ch["shows"][(slot + idx) % len(ch["shows"])]
                dur = 3600 if (slot + idx) % 3 == 0 else 1800
                ch_progs.append({
                    "channel_id": cid,
                    "start": t,
                    "stop": t + dur,
                    "title": sanitize_ascii(title, 48),
                    "subtitle": sanitize_ascii(subtitle, 40),
                    "desc": sanitize_ascii(desc, 140),
                })
                t += dur
            programs[cid] = ch_progs

        return {
            "mode": "demo",
            "server_time": now,
            "tz_offset": local_tz_offset_seconds(),
            "channels": channels,
            "programs": programs,
        }

    def _fetch_tunarr_guide(self) -> Dict[str, Any]:
        now = int(time.time())
        win_start = now - 1800      # 30 min ago
        win_end = now + 4 * 3600    # 4 hours ahead

        raw_channels = json.loads(self._http_get("/api/channels", timeout=8.0).decode("utf-8"))
        if not isinstance(raw_channels, list):
            raw_channels = raw_channels.get("channels", []) if isinstance(raw_channels, dict) else []

        m3u_map = self._fetch_m3u_map()

        channels: List[Dict[str, Any]] = []
        id_by_xmltv_key: Dict[str, str] = {}
        stream_urls: Dict[str, str] = {}

        for ch in raw_channels:
            cid = str(ch.get("id") or ch.get("uuid") or ch.get("number"))
            num = int(ch.get("number") or 0)
            name = sanitize_ascii(str(ch.get("name") or f"CH {num}"), 24)
            group = sanitize_ascii(str(ch.get("groupTitle") or ch.get("group") or "TV"), 18)
            channels.append({
                "id": cid,
                "number": num,
                "name": name,
                "group": group,
            })
            # XMLTV may reference channel by id, number, or "{num}.tunarr"
            id_by_xmltv_key[cid] = cid
            id_by_xmltv_key[str(num)] = cid
            id_by_xmltv_key[f"{num}.tunarr"] = cid
            id_by_xmltv_key[f"C{num}.tunarr"] = cid

            url = (
                m3u_map.get(cid)
                or m3u_map.get(str(num))
                or f"{self.base_url}/stream/channels/{urllib.parse.quote(cid)}.ts"
            )
            stream_urls[cid] = url

        channels.sort(key=lambda c: (c["number"], c["name"]))
        channels = channels[:64]  # Cap for Wii memory safety

        programs: Dict[str, List[Dict[str, Any]]] = {c["id"]: [] for c in channels}

        # Fetch XMLTV guide
        xml_bytes = None
        for path in ("/api/xmltv.xml", "/api/xmltv"):
            try:
                xml_bytes = self._http_get(path, timeout=12.0)
                if xml_bytes and b"<tv" in xml_bytes[:512]:
                    break
            except Exception:
                continue

        if xml_bytes:
            try:
                root = ET.fromstring(xml_bytes)
                # Map XMLTV <channel id="..."> display names / numbers too
                for ch_el in root.findall("channel"):
                    xid = ch_el.attrib.get("id", "")
                    if xid and xid not in id_by_xmltv_key:
                        for dn in ch_el.findall("display-name"):
                            txt = (dn.text or "").strip()
                            if txt in id_by_xmltv_key:
                                id_by_xmltv_key[xid] = id_by_xmltv_key[txt]
                                break

                for prog_el in root.findall("programme"):
                    xch = prog_el.attrib.get("channel", "")
                    cid = id_by_xmltv_key.get(xch)
                    if not cid or cid not in programs:
                        continue
                    start_ts = parse_xmltv_time(prog_el.attrib.get("start", ""))
                    stop_ts = parse_xmltv_time(prog_el.attrib.get("stop", ""))
                    if start_ts is None or stop_ts is None:
                        continue
                    if stop_ts <= win_start or start_ts >= win_end:
                        continue
                    title_el = prog_el.find("title")
                    sub_el = prog_el.find("sub-title")
                    desc_el = prog_el.find("desc")
                    programs[cid].append({
                        "channel_id": cid,
                        "start": start_ts,
                        "stop": stop_ts,
                        "title": sanitize_ascii(title_el.text if title_el is not None else "Untitled", 48),
                        "subtitle": sanitize_ascii(sub_el.text if sub_el is not None else "", 40),
                        "desc": sanitize_ascii(desc_el.text if desc_el is not None else "", 140),
                    })
            except ET.ParseError as exc:
                print(f"[warn] XMLTV parse error: {exc}", file=sys.stderr)

        # Sort & cap programs per channel; fallback to now_playing if empty
        for ch in channels:
            cid = ch["id"]
            plist = programs[cid]
            plist.sort(key=lambda p: p["start"])
            if not plist:
                try:
                    np = json.loads(
                        self._http_get(f"/api/channels/{urllib.parse.quote(cid)}/now_playing", timeout=3.0).decode("utf-8")
                    )
                    title = np.get("title") or np.get("name") or ch["name"]
                    start_ms = np.get("startTime") or (now * 1000)
                    dur_ms = np.get("duration") or (1800 * 1000)
                    plist.append({
                        "channel_id": cid,
                        "start": int(start_ms // 1000),
                        "stop": int((start_ms + dur_ms) // 1000),
                        "title": sanitize_ascii(str(title), 48),
                        "subtitle": sanitize_ascii(str(np.get("episodeTitle") or ""), 40),
                        "desc": sanitize_ascii(str(np.get("summary") or ""), 140),
                    })
                except Exception:
                    plist.append({
                        "channel_id": cid,
                        "start": now - (now % 1800),
                        "stop": now - (now % 1800) + 3600,
                        "title": ch["name"],
                        "subtitle": "Live Broadcast",
                        "desc": "No guide data available for this channel.",
                    })
            programs[cid] = plist[:8]

        self._stream_urls = stream_urls
        return {
            "mode": "tunarr",
            "server_time": now,
            "tz_offset": local_tz_offset_seconds(),
            "channels": channels,
            "programs": programs,
        }

    def get_guide(self, force: bool = False) -> Dict[str, Any]:
        with self._lock:
            now = time.time()
            if not force and self._cached_guide is not None and (now - self._cached_at) < self.cache_ttl:
                # Refresh server_time on cached responses so the Wii clock stays accurate
                self._cached_guide["server_time"] = int(now)
                return self._cached_guide
            if self.demo:
                guide = self._build_demo_guide()
            else:
                try:
                    guide = self._fetch_tunarr_guide()
                except Exception:
                    # Auto re-discover Tunarr if saved/default URL stopped responding
                    found = discover_tunarr(preferred_url=None, scan_lan=self.scan_lan)
                    if found and found != self.base_url:
                        self.base_url = found.rstrip("/")
                        guide = self._fetch_tunarr_guide()
                    else:
                        raise
            self._cached_guide = guide
            self._cached_at = now
            return guide

    def get_stream_source(self, channel_id: str) -> Tuple[str, Optional[Dict[str, Any]]]:
        if self.demo:
            for ch in DEMO_CHANNELS:
                if ch["id"] == channel_id or str(ch["number"]) == channel_id:
                    return ("demo", ch)
            return ("demo", None)
        if not self._stream_urls:
            self.get_guide(force=True)
        url = self._stream_urls.get(channel_id)
        if not url:
            url = f"{self.base_url}/stream/channels/{urllib.parse.quote(channel_id)}.ts"
        return ("url", {"url": url})


# ---------------------------------------------------------------------------
# Active FFmpeg process tracker (1 active tuner per Wii IP for snappy surfing)
# ---------------------------------------------------------------------------

class StreamManager:
    def __init__(self, ffmpeg_bin: str, width: int, height: int, fps: str, vbitrate: str, abitrate: str):
        self.ffmpeg_bin = ffmpeg_bin
        self.width = width
        self.height = height
        self.fps = fps
        self.vbitrate = vbitrate
        self.abitrate = abitrate
        self._lock = threading.Lock()
        self._active_by_client: Dict[str, subprocess.Popen] = {}
        self._requests = {}

    def begin_request(self, client_ip):
        token = object()
        with self._lock:
            self._requests[client_ip] = token
        return token

    def stop_client(self, client_ip: str) -> None:
        with self._lock:
            proc = self._active_by_client.pop(client_ip, None)
        if proc is not None:
            self._kill_proc(proc)

    def stop_all(self) -> None:
        with self._lock:
            procs = list(self._active_by_client.values())
            self._active_by_client.clear()
            self._requests.clear()
        for proc in procs:
            self._kill_proc(proc)

    @staticmethod
    def _kill_proc(proc: subprocess.Popen) -> None:
        if proc.poll() is not None:
            return
        try:
            proc.terminate()
            proc.wait(timeout=1.0)
        except Exception:
            try:
                proc.kill()
                proc.wait(timeout=1.0)
            except Exception:
                pass

    def build_ffmpeg_cmd(
        self,
        source_kind: str,
        source_info: Dict[str, Any],
        aspect: str = "fit",
        res: str = "std",
    ) -> List[str]:
        if res == "low":
            w, h = 384, 288
            vbr = "950k"
            maxr = "1300k"
        else:
            w, h = self.width, self.height
            vbr = self.vbitrate
            maxr = "2000k"

        cmd = [self.ffmpeg_bin, "-hide_banner", "-loglevel", "error"]

        if source_kind == "demo":
            vf_src = source_info["video_filter"].format(w=w, h=h, fps=self.fps)
            af_src = source_info["audio_filter"]
            cmd += [
                "-re",
                "-f", "lavfi", "-i", vf_src,
                "-f", "lavfi", "-i", af_src,
                "-vf", "format=yuv420p",
            ]
        else:
            url = source_info["url"]
            if aspect == "crop":
                # Center-crop 16:9 to fill 4:3 CRT edge-to-edge
                vf = f"scale={w}:{h}:force_original_aspect_ratio=increase,crop={w}:{h},setsar=1,format=yuv420p"
            elif aspect == "stretch":
                vf = f"scale={w}:{h},setsar=1,format=yuv420p"
            else:
                # Letterbox 16:9 cleanly inside 4:3 CRT; 4:3 fills edge-to-edge
                vf = f"scale={w}:{h}:force_original_aspect_ratio=decrease,pad={w}:{h}:(ow-iw)/2:(oh-ih)/2:black,setsar=1,format=yuv420p"
            cmd += [
                "-probesize", "1M",
                "-analyzeduration", "2500000",
                "-fflags", "+genpts+discardcorrupt+nobuffer",
            ]
            if ".m3u8" not in url.lower() and "mode=hls" not in url.lower():
                cmd += ["-reconnect", "1", "-reconnect_streamed", "1", "-reconnect_delay_max", "3"]
            cmd += [
                "-rw_timeout", "15000000",
                "-i", url,
                "-ss", "0.5",        # Trim live-TS/HLS startup keyframe skew so V & A start aligned (<15ms)
                "-map", "0:v:0",
                "-map", "0:a:0?",
                "-sn", "-dn",
                "-vf", vf,
                "-af", "aresample=async=1000",
                "-fps_mode", "cfr",
            ]

        cmd += [
            "-r", self.fps,
            "-c:v", "mpeg1video",
            "-b:v", vbr,
            "-maxrate", maxr,
            "-bufsize", "800k",
            "-bf", "0",          # No B-frames: lower latency & RAM on Wii
            "-g", "30",          # Keyframe every ~1s for fast channel tuning
            "-qmin", "3",
            "-qmax", "14",
            "-c:a", "mp2",
            "-ar", "48000",
            "-ac", "2",
            "-b:a", self.abitrate,
            "-max_interleave_delta", "0",
            "-f", "mpeg",
            "-flush_packets", "1",
            "pipe:1",
        ]
        return cmd

    def start_stream(
        self,
        client_ip: str,
        source_kind: str,
        source_info: Dict[str, Any],
        aspect: str = "fit",
        res: str = "std",
        request_token=None,
    ) -> subprocess.Popen:
        cmd = self.build_ffmpeg_cmd(source_kind, source_info, aspect=aspect, res=res)
        # Serialize replacement: simultaneous requests must never orphan a tuner.
        with self._lock:
            if request_token is not None and self._requests.get(client_ip) is not request_token:
                raise RuntimeError("Tune request superseded")
            old = self._active_by_client.pop(client_ip, None)
            if old is not None:
                self._kill_proc(old)
            proc = subprocess.Popen(
                cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, bufsize=0,
                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
            )
            self._active_by_client[client_ip] = proc
        proc.stream_errors = deque(maxlen=12)
        def drain_errors():
            try:
                while True:
                    line = proc.stderr.readline(1024)
                    if not line:
                        break
                    proc.stream_errors.append(line.decode("utf-8", errors="replace").strip())
            finally:
                proc.stderr.close()
        threading.Thread(target=drain_errors, daemon=True).start()
        print(f"[stream] {client_ip} tuned", flush=True)
        return proc

    def release_proc(self, client_ip: str, proc: subprocess.Popen) -> None:
        with self._lock:
            if self._active_by_client.get(client_ip) is proc:
                self._active_by_client.pop(client_ip, None)
        self._kill_proc(proc)


# ---------------------------------------------------------------------------
# HTTP Request Handler
# ---------------------------------------------------------------------------

class BridgeHTTPServer(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True

    def __init__(self, server_address, handler_class, tunarr: TunarrClient, streams: StreamManager):
        self.tunarr = tunarr
        self.streams = streams
        self.stream_timeout = 15.0
        self.startup_timeout = 30.0
        super().__init__(server_address, handler_class)


class BridgeHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"

    def log_message(self, fmt: str, *args: Any) -> None:
        print(f"[http] {self.client_address[0]} - {fmt % args}", flush=True)

    def _send_bytes(self, status: int, content_type: str, payload: bytes) -> None:
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(payload)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(payload)

    def do_GET(self) -> None:
        parsed = urllib.parse.urlparse(self.path)
        path = parsed.path
        qs = urllib.parse.parse_qs(parsed.query)

        if path in ("/", "/api/health"):
            try:
                guide = self.server.tunarr.get_guide()  # type: ignore[attr-defined]
                info = {
                    "ok": True,
                    "mode": guide["mode"],
                    "tunarr": self.server.tunarr.base_url,  # type: ignore[attr-defined]
                    "server_time": guide["server_time"],
                    "tz_offset": guide["tz_offset"],
                    "width": self.server.streams.width,     # type: ignore[attr-defined]
                    "height": self.server.streams.height,   # type: ignore[attr-defined]
                    "channel_count": len(guide["channels"]),
                }
                self._send_bytes(200, "application/json", json.dumps(info, indent=2).encode("utf-8"))
            except Exception as exc:
                err = {"ok": False, "error": str(exc)}
                self._send_bytes(502, "application/json", json.dumps(err).encode("utf-8"))
            return

        if path == "/api/guide.json":
            try:
                force = qs.get("refresh", ["0"])[0] == "1"
                guide = self.server.tunarr.get_guide(force=force)  # type: ignore[attr-defined]
                self._send_bytes(200, "application/json", json.dumps(guide).encode("utf-8"))
            except Exception as exc:
                self._send_bytes(502, "application/json", json.dumps({"error": str(exc)}).encode("utf-8"))
            return

        if path == "/api/guide.tsv":
            try:
                force = qs.get("refresh", ["0"])[0] == "1"
                guide = self.server.tunarr.get_guide(force=force)  # type: ignore[attr-defined]
                lines: List[str] = [
                    f"HEADER\t{guide['server_time']}\t{guide['tz_offset']}\t{guide['mode']}\t{len(guide['channels'])}"
                ]
                for ch in guide["channels"]:
                    lines.append(f"CH\t{ch['id']}\t{ch['number']}\t{ch['name']}\t{ch['group']}")
                    for prog in guide["programs"].get(ch["id"], []):
                        lines.append(
                            f"PROG\t{ch['id']}\t{prog['start']}\t{prog['stop']}\t"
                            f"{prog['title']}\t{prog['subtitle']}\t{prog['desc']}"
                        )
                body = ("\n".join(lines) + "\n").encode("ascii", errors="ignore")
                self._send_bytes(200, "text/plain; charset=ascii", body)
            except Exception as exc:
                self._send_bytes(502, "text/plain; charset=ascii", f"ERROR\t{sanitize_ascii(str(exc))}\n".encode("ascii"))
            return

        if path.startswith("/stream/"):
            raw_id = path[len("/stream/"):]
            if raw_id.endswith(".mpg"):
                raw_id = raw_id[:-4]
            channel_id = urllib.parse.unquote(raw_id)
            aspect = qs.get("aspect", ["stretch"])[0]
            res = qs.get("res", ["std"])[0]
            self._handle_stream(channel_id, aspect=aspect, res=res)
            return

        self._send_bytes(404, "text/plain", b"Not Found\n")

    def _handle_stream(self, channel_id: str, aspect: str, res: str) -> None:
        tunarr: TunarrClient = self.server.tunarr   # type: ignore[attr-defined]
        streams: StreamManager = self.server.streams # type: ignore[attr-defined]
        client_ip = self.client_address[0]

        if aspect not in ("fit", "crop", "stretch") or res not in ("std", "low"):
            self._send_bytes(400, "text/plain", b"Invalid aspect or resolution\n")
            return
        self.connection.settimeout(10.0)
        token = streams.begin_request(client_ip)
        try:
            kind, info = tunarr.get_stream_source(channel_id)
            if info is None:
                self._send_bytes(404, "text/plain", b"Unknown channel\n")
                return
        except Exception as exc:
            self._send_bytes(502, "text/plain", f"Stream error: {exc}\n".encode())
            return
        candidates = [info]
        if kind == "url":
            url = info["url"]
            if "streamMode=hls" in url:
                candidates.append({"url": url.replace("streamMode=hls", "streamMode=mpegts")})
            elif "streamMode=mpegts" in url:
                candidates.append({"url": url.replace("streamMode=mpegts", "streamMode=hls")})
        for index, candidate in enumerate(candidates):
            try:
                proc = streams.start_stream(client_ip, kind, candidate, aspect=aspect, res=res, request_token=token)
            except Exception as exc:
                if index + 1 < len(candidates):
                    continue
                self._send_bytes(502, "text/plain", b"Cannot start transcoder; Wii will retry automatically\n")
                return
            if self._serve_encoder(channel_id, client_ip, proc, index + 1 == len(candidates)):
                return

    def _serve_encoder(self, channel_id, client_ip, proc, last_candidate):
        streams = self.server.streams
        assert proc.stdout is not None
        finished = threading.Event()
        last_output = [time.monotonic()]
        started = threading.Event()
        timed_out = threading.Event()

        # A blocked pipe read cannot use socket timeouts. Kill a stalled encoder
        # to unblock it, both before the first byte and during live playback.
        def watchdog():
            while not finished.wait(0.1):
                if time.monotonic() - last_output[0] >= (self.server.stream_timeout if started.is_set() else self.server.startup_timeout):
                    timed_out.set()
                    streams._kill_proc(proc)
                    return
        watcher = threading.Thread(target=watchdog, daemon=True)
        watcher.start()
        try:
            first = proc.stdout.read(16384)
            if not first:
                reason = "Upstream stream timed out" if timed_out.is_set() else "Transcoder failed to start"
                errors = " | ".join(list(getattr(proc, "stream_errors", ())))
                print(f"[stream] {channel_id}: {reason}: {sanitize_ascii(errors, 600)}", flush=True)
                if not last_candidate:
                    return False
                self._send_bytes(504 if timed_out.is_set() else 502, "text/plain",
                                 (reason + "; Wii will retry automatically\n").encode())
                return True
            started.set()
            last_output[0] = time.monotonic()
            self.send_response(200)
            self.send_header("Content-Type", "video/mpeg")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(first)
            while True:
                chunk = proc.stdout.read(16384)
                if not chunk:
                    break
                last_output[0] = time.monotonic()
                self.wfile.write(chunk)
        except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError, OSError):
            pass
        finally:
            finished.set()
            watcher.join(timeout=2.0)
            streams.release_proc(client_ip, proc)
            proc.stdout.close()
            print(f"[stream] {client_ip} closed channel {channel_id}", flush=True)
        return True


# ---------------------------------------------------------------------------
# Entrypoint
# ---------------------------------------------------------------------------

def main() -> None:
    parser = argparse.ArgumentParser(description="WiiTunarr Companion Bridge (4:3 CRT MPEG-1/MP2)")
    parser.add_argument("--tunarr", default=os.environ.get("TUNARR_URL", ""),
                        help="Tunarr base URL (if omitted, auto-discovers localhost & LAN)")
    parser.add_argument("--no-scan", action="store_true", help="Disable LAN /24 Tunarr auto-scan")
    parser.add_argument("--host", default="0.0.0.0", help="Bind address (default: 0.0.0.0)")
    parser.add_argument("--port", type=int, default=8099, help="Listen port (default: 8099)")
    parser.add_argument("--width", type=int, default=448, help="Output 4:3 width, multiple of 16 (default: 448)")
    parser.add_argument("--height", type=int, default=336, help="Output 4:3 height, multiple of 16 (default: 336)")
    parser.add_argument("--fps", default="29.97", help="Output framerate (default: 29.97)")
    parser.add_argument("--vbitrate", default="1400k", help="MPEG-1 video bitrate (default: 1400k)")
    parser.add_argument("--abitrate", default="128k", help="MP2 audio bitrate (default: 128k)")
    parser.add_argument("--ffmpeg", default="ffmpeg", help="Path to ffmpeg binary (default: ffmpeg)")
    parser.add_argument("--demo", action="store_true", help="Run with 8 built-in demo channels (no Tunarr required)")
    args = parser.parse_args()

    tunarr_url = args.tunarr.strip()
    if not args.demo:
        found = discover_tunarr(preferred_url=tunarr_url or None, scan_lan=not args.no_scan)
        if found:
            tunarr_url = found
        else:
            tunarr_url = tunarr_url or load_saved_tunarr_url() or "http://127.0.0.1:8000"
            print(f"[warn] Could not auto-detect Tunarr yet; will retry {tunarr_url} (or edit {bridge_ini_path()})", flush=True)
    else:
        tunarr_url = tunarr_url or "http://127.0.0.1:8000"

    ffmpeg_path = resolve_ffmpeg_bin(args.ffmpeg)
    if not ffmpeg_path:
        print("=" * 60)
        print("  ERROR: FFmpeg was not found!")
        print("  Fix: Either install FFmpeg in your system PATH, or drop")
        print(f"       ffmpeg.exe into: {app_dir()}")
        print("=" * 60, flush=True)
        ffmpeg_path = args.ffmpeg

    tunarr = TunarrClient(base_url=tunarr_url, demo=args.demo, scan_lan=not args.no_scan)
    streams = StreamManager(
        ffmpeg_bin=ffmpeg_path,
        width=args.width,
        height=args.height,
        fps=args.fps,
        vbitrate=args.vbitrate,
        abitrate=args.abitrate,
    )

    httpd = BridgeHTTPServer((args.host, args.port), BridgeHandler, tunarr, streams)
    lan_ip = get_local_lan_ip()
    stop_event = threading.Event()
    start_udp_beacon(args.port, stop_event)

    def _shutdown(signum, frame):
        print("\n[bridge] Shutting down...", flush=True)
        stop_event.set()
        streams.stop_all()
        threading.Thread(target=httpd.shutdown, daemon=True).start()

    signal.signal(signal.SIGINT, _shutdown)
    signal.signal(signal.SIGTERM, _shutdown)

    mode_str = "DEMO MODE (8 simulated channels)" if args.demo else f"TUNARR ({tunarr.base_url})"
    print("=" * 60)
    print("  WiiTunarr Companion Bridge v1.4.1 (Stream Recovery)")
    print("=" * 60)
    print(f"  Mode       : {mode_str}")
    print(f"  FFmpeg     : {ffmpeg_path}")
    print(f"  Config     : {bridge_ini_path()}")
    print(f"  Video      : {args.width}x{args.height} @ {args.fps} fps (MPEG-1 {args.vbitrate} + MP2 {args.abitrate})")
    print(f"  Wii Auto   : UDP discovery beacon active on port {args.port}")
    print(f"  Wii Manual : host={lan_ip}  port={args.port}")
    print(f"  Dolphin    : host=127.0.0.1  port={args.port}")
    print(f"  Health URL : http://{lan_ip}:{args.port}/api/health")
    print("=" * 60, flush=True)

    try:
        httpd.serve_forever()
    finally:
        stop_event.set()
        streams.stop_all()
        httpd.server_close()


if __name__ == "__main__":
    main()
