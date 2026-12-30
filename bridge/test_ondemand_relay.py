import os
import threading
import unittest
from http.client import HTTPConnection
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from unittest.mock import patch

from ondemand_relay import handle


class Library(BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200)
        self.send_header("X-Wii-Next", "00000000000000000001")
        self.end_headers()
        self.wfile.write(self.path.encode() + b"\n" + self.headers["X-Wii-Continue"].encode())


class Relay(BaseHTTPRequestHandler):
    def do_GET(self):
        if not handle(self, self.path.partition("?")[0]):
            self.send_error(404)


class RelayTest(unittest.TestCase):
    def test_catalog_stream_and_access_control(self):
        with ThreadingHTTPServer(("127.0.0.1", 0), Library) as backend, ThreadingHTTPServer(("127.0.0.1", 0), Relay) as bridge:
            for server in (backend, bridge):
                threading.Thread(target=server.serve_forever, daemon=True).start()
            try:
                with patch.dict(os.environ, {"WIIFLIX_LIBRARY_PORT": str(backend.server_port), "WIIFLIX_LIBRARY_CLIENTS": "127.0.0.1"}):
                    paths = ["/wfx/version", "/wfx/data/01234567/0", "/wfx/art/01234567",
                             "/wfx/audio/00000000000000000001", "/stream/00000000000000000001-20-a0.mpg"]
                    for path in paths:
                        c = HTTPConnection("127.0.0.1", bridge.server_port, timeout=3)
                        c.request("GET", path, headers={"X-Wii-Continue": "1"})
                        r = c.getresponse()
                        self.assertEqual(r.status, 200)
                        self.assertEqual(r.getheader("X-Wii-Next"), "00000000000000000001")
                        self.assertEqual(r.read(), path.encode() + b"\n1")
                        c.close()
                    c = HTTPConnection("127.0.0.1", bridge.server_port, timeout=3)
                    c.request("GET", "/wfx/../../secret")
                    self.assertEqual(c.getresponse().status, 404)
                    c.close()
                    os.environ["WIIFLIX_LIBRARY_CLIENTS"] = ""
                    c = HTTPConnection("127.0.0.1", bridge.server_port, timeout=3)
                    c.request("GET", "/wfx/version")
                    self.assertEqual(c.getresponse().status, 403)
                    c.close()
            finally:
                for server in (backend, bridge):
                    server.shutdown()


if __name__ == "__main__":
    unittest.main()
