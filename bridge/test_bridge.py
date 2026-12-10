"""Regression checks, including real FFmpeg streams and HTTP endpoints."""
import concurrent.futures
import datetime
import json
import shutil
import subprocess
import sys
import threading
import time
import unittest
import urllib.error
import urllib.request
from unittest.mock import patch

import wiitunarr_bridge as bridge


class BridgeTests(unittest.TestCase):
    def test_xmltv_offsets_and_invalid_input(self):
        self.assertEqual(bridge.parse_xmltv_time('20261209183000 -0600'),
                         int(datetime.datetime(2026, 12, 10, 0, 30, tzinfo=datetime.timezone.utc).timestamp()))
        for value in ('20261209183000 +2460', '20261309183000', '20261209183000 garbage'):
            self.assertIsNone(bridge.parse_xmltv_time(value))

    def test_64_channel_guide_fits_wii(self):
        client = bridge.TunarrClient('http://example.invalid')
        now = int(time.time())
        channels = [{'id': str(i), 'number': i, 'name': f'Channel {i}'} for i in range(64)]
        def stamp(t):
            return datetime.datetime.fromtimestamp(t, datetime.timezone.utc).strftime('%Y%m%d%H%M%S +0000')
        programmes = ''.join(
            f'<programme channel="{i}" start="{stamp(now+j*900)}" stop="{stamp(now+(j+1)*900)}"><title>Show</title></programme>'
            for i in range(64) for j in range(16))
        def get(path, timeout=8):
            return json.dumps(channels).encode() if path == '/api/channels' else f'<tv>{programmes}</tv>'.encode()
        with patch.object(client, '_http_get', side_effect=get), patch.object(client, '_fetch_m3u_map', return_value={}):
            guide = client.get_guide()
        self.assertEqual(len(guide['channels']), 64)
        self.assertEqual(sum(map(len, guide['programs'].values())), 512)
        self.assertTrue(all(len(p) == 8 for p in guide['programs'].values()))

    def test_unknown_channel_does_not_tune_another_channel(self):
        self.assertEqual(bridge.TunarrClient('', demo=True).get_stream_source('missing'), ('demo', None))

    def test_no_scan_is_respected_on_retry(self):
        client = bridge.TunarrClient('http://example.invalid', scan_lan=False)
        with patch.object(client, '_fetch_tunarr_guide', side_effect=OSError('offline')), patch.object(bridge, 'discover_tunarr', return_value=None) as discover:
            with self.assertRaises(OSError):
                client.get_guide()
            discover.assert_called_once_with(preferred_url=None, scan_lan=False)

    @unittest.skipUnless(shutil.which('ffmpeg') and shutil.which('ffprobe'), 'FFmpeg tools required')
    def test_real_streams_and_concurrent_replacement(self):
        manager = bridge.StreamManager('ffmpeg', 448, 336, '29.97', '1400k', '128k')
        try:
            for res, dimensions in [('std', (448, 336)), ('low', (384, 288))]:
                cmd = manager.build_ffmpeg_cmd('demo', bridge.DEMO_CHANNELS[0], res=res)
                cmd[-1:-1] = ['-t', '0.5']
                data = subprocess.run(cmd, capture_output=True, timeout=15, check=True).stdout
                self.assertIn(b'\x00\x00\x01\xba', data[:2048])
                result = subprocess.run(['ffprobe', '-v', 'error', '-show_streams', '-of', 'json', '-i', 'pipe:0'], input=data, capture_output=True, check=True, timeout=10)
                streams = json.loads(result.stdout)['streams']
                video = next(s for s in streams if s['codec_type'] == 'video')
                audio = next(s for s in streams if s['codec_type'] == 'audio')
                self.assertEqual((video['width'], video['height']), dimensions)
                self.assertEqual(video['codec_name'], 'mpeg1video')
                self.assertEqual((audio['codec_name'], audio['sample_rate'], audio['channels']), ('mp2', '48000', 2))
            with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
                procs = list(pool.map(lambda _: manager.start_stream('test-wii', 'demo', bridge.DEMO_CHANNELS[0]), range(12)))
            alive = [p for p in procs if p.poll() is None]
            self.assertEqual(len(alive), 1)
            # A late cleanup from an older handler must not kill the new tuner.
            for p in procs:
                if p is not alive[0]:
                    manager.release_proc('test-wii', p)
            self.assertIsNone(alive[0].poll())
        finally:
            manager.stop_all()
            for p in locals().get('procs', []):
                p.stdout.close()
        self.assertTrue(all(p.poll() is not None for p in procs))

    def test_http_contract(self):
        client = bridge.TunarrClient('', demo=True)
        manager = bridge.StreamManager('ffmpeg', 448, 336, '29.97', '1400k', '128k')
        server = bridge.BridgeHTTPServer(('127.0.0.1', 0), bridge.BridgeHandler, client, manager)
        worker = threading.Thread(target=server.serve_forever)
        worker.start()
        base = f'http://127.0.0.1:{server.server_port}'
        try:
            for endpoint in ('/api/health', '/api/guide.json', '/api/guide.tsv'):
                with urllib.request.urlopen(base + endpoint, timeout=5) as response:
                    body = response.read()
                    self.assertEqual(response.status, 200)
                    self.assertEqual(len(body), int(response.headers['Content-Length']))
            for endpoint, code in [('/stream/missing.mpg', 404), ('/stream/demo-2.mpg?res=huge', 400)]:
                with self.assertRaises(urllib.error.HTTPError) as error:
                    urllib.request.urlopen(base + endpoint, timeout=5)
                self.assertEqual(error.exception.code, code)
                error.exception.close()
        finally:
            server.shutdown()
            worker.join()
            server.server_close()
            manager.stop_all()

    def test_superseded_fallback_cannot_cancel_new_channel(self):
        manager = bridge.StreamManager('ffmpeg', 448, 336, '29.97', '1400k', '128k')
        older = manager.begin_request('wii')
        newer = manager.begin_request('wii')
        with patch.object(manager, 'build_ffmpeg_cmd', return_value=[sys.executable, '-c', 'import time; time.sleep(30)']):
            current = manager.start_stream('wii', 'demo', {}, request_token=newer)
            try:
                with self.assertRaisesRegex(RuntimeError, 'superseded'):
                    manager.start_stream('wii', 'demo', {}, request_token=older)
                self.assertIsNone(current.poll())
            finally:
                manager.stop_all()
                current.stdout.close()

    def test_alternate_stream_mode_after_failed_start(self):
        client = bridge.TunarrClient('', demo=True)
        manager = bridge.StreamManager('ffmpeg', 448, 336, '29.97', '1400k', '128k')
        server = bridge.BridgeHTTPServer(('127.0.0.1', 0), bridge.BridgeHandler, client, manager)
        worker = threading.Thread(target=server.serve_forever)
        worker.start()
        commands = [
            [sys.executable, '-c', 'raise SystemExit(1)'],
            [sys.executable, '-c', 'import sys; sys.stdout.buffer.write(bytes.fromhex("000001ba")*1024)'],
        ]
        try:
            with patch.object(client, 'get_stream_source', return_value=('url', {'url': 'http://tunarr.invalid/channel?streamMode=hls'})), patch.object(manager, 'build_ffmpeg_cmd', side_effect=commands) as build:
                with urllib.request.urlopen(f'http://127.0.0.1:{server.server_port}/stream/test.mpg', timeout=5) as response:
                    self.assertEqual(response.status, 200)
                    self.assertEqual(len(response.read()), 4096)
                self.assertIn('streamMode=mpegts', build.call_args_list[1].args[1]['url'])
        finally:
            server.shutdown()
            worker.join()
            manager.stop_all()
            server.server_close()

    def test_failed_and_stalled_encoders_then_recovery(self):
        client = bridge.TunarrClient('', demo=True)
        manager = bridge.StreamManager('ffmpeg', 448, 336, '29.97', '1400k', '128k')
        server = bridge.BridgeHTTPServer(('127.0.0.1', 0), bridge.BridgeHandler, client, manager)
        server.stream_timeout = 0.5
        server.startup_timeout = 0.5
        worker = threading.Thread(target=server.serve_forever)
        worker.start()
        url = f'http://127.0.0.1:{server.server_port}/stream/demo-2.mpg'
        commands = [
            [sys.executable, '-c', 'import sys; print("bad upstream", file=sys.stderr); sys.exit(1)'],
            [sys.executable, '-c', 'import time; time.sleep(60)'],
            [sys.executable, '-c', 'import sys,time; sys.stdout.buffer.write(bytes.fromhex("000001ba")*1024); sys.stdout.buffer.flush(); time.sleep(60)'],
        ]
        procs = []
        original_start = manager.start_stream
        def track(*args, **kwargs):
            proc = original_start(*args, **kwargs)
            procs.append(proc)
            return proc
        try:
            with patch.object(manager, 'build_ffmpeg_cmd', side_effect=commands), patch.object(manager, 'start_stream', side_effect=track):
                for expected in (502, 504):
                    with self.assertRaises(urllib.error.HTTPError) as error:
                        urllib.request.urlopen(url, timeout=5)
                    self.assertEqual(error.exception.code, expected)
                    self.assertIn(b'retry automatically', error.exception.read())
                    error.exception.close()
                # Encoder starts, then stalls: HTTP body must end, not hang.
                with urllib.request.urlopen(url, timeout=5) as response:
                    self.assertEqual(response.status, 200)
                    self.assertEqual(len(response.read()), 4096)
            # A failed/stalled channel must not break the bridge's next tune.
            if shutil.which('ffmpeg'):
                server.stream_timeout = 10
                server.startup_timeout = 10
                with urllib.request.urlopen(url, timeout=10) as response:
                    self.assertIn(b'\x00\x00\x01\xba', response.read(16384)[:2048])
        finally:
            server.shutdown()
            worker.join()
            manager.stop_all()
            server.server_close()
        self.assertTrue(all(p.poll() is not None for p in procs))


if __name__ == '__main__':
    unittest.main(verbosity=2)
