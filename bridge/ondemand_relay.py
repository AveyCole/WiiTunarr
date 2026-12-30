"""Relay WiiFlix library requests to the optional loopback service."""
import http.client
import ipaddress
import os
import re

ROUTE = re.compile(r"/(?:wfx/(?:version|data/[0-9a-f]{8}/[0-9]{1,9}|art/[0-9a-f]{8}|audio/[0-9a-f]{20})|stream/[0-9a-f]{20}-[0-9]{1,6}(?:-a[0-9]{1,3})?[.]mpg)")
HEADERS = ("Content-Type", "Content-Length", "X-Wii-Next")


def handle(handler, path):
    if not ROUTE.fullmatch(path):
        return False
    clients = os.environ.get("WIIFLIX_LIBRARY_CLIENTS", "").split(",")
    try:
        address = ipaddress.ip_address(handler.client_address[0])
        authorized = any(address == ipaddress.ip_address(entry.strip()) for entry in clients if entry.strip())
        port = int(os.environ.get("WIIFLIX_LIBRARY_PORT", "8117"))
    except ValueError:
        authorized = False
    if not authorized:
        handler.send_error(403)
        return True

    connection = http.client.HTTPConnection("127.0.0.1", port, timeout=20)
    try:
        connection.request("GET", path, headers={"X-Wii-Continue": handler.headers.get("X-Wii-Continue", "0")})
        upstream = connection.getresponse()
    except (OSError, http.client.HTTPException):
        connection.close()
        handler.send_error(502, "On Demand service unavailable")
        return True

    try:
        handler.send_response(upstream.status)
        for name in HEADERS:
            value = upstream.getheader(name)
            if value is not None:
                handler.send_header(name, value)
        handler.send_header("Connection", "close")
        handler.end_headers()
        while chunk := upstream.read1(32768):
            handler.wfile.write(chunk)
    except (OSError, http.client.HTTPException):
        pass
    finally:
        handler.close_connection = True
        connection.close()
    return True
