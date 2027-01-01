from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
from http.client import HTTPConnection
import json
import os
import socket
import struct
import tempfile
import threading
import unittest
import urllib.parse
import zlib

import vivid_webui_server as webui


ENDPOINT = "/api/wallpaper/screenshot"


def png_bytes():
    # Keep the PNG larger than a control frame to exercise the descriptor path.
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))

    header = struct.pack(">IIBBBBB", 256, 64, 8, 6, 0, 0, 0)
    rows = (b"\0" + bytes(range(256)) * 4) * 64
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header)
            + chunk(b"IDAT", zlib.compress(rows, level=0)) + chunk(b"IEND", b""))


class ScreenshotTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(directory.cleanup)
        cls.producer = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        cls.addClassCleanup(cls.producer.close)
        cls.producer.bind(os.path.join(directory.name, "display.sock"))
        cls.producer.listen()
        cls.producer.settimeout(3)
        cls.http = webui.ThreadingHTTPServer(("127.0.0.1", 0), webui.VividWebUIHandler)
        cls.http.socket_path = cls.producer.getsockname()
        thread = threading.Thread(target=cls.http.serve_forever, args=(0.01,), daemon=True)
        thread.start()
        cls.addClassCleanup(cls.http.server_close)
        cls.addClassCleanup(thread.join)
        cls.addClassCleanup(cls.http.shutdown)

    def request(self, query="", headers=None, post=None):
        client = HTTPConnection(*self.http.server_address, timeout=4)
        try:
            if post:
                client.request("POST", "/api/control", json.dumps(post))
            else:
                client.request("GET", ENDPOINT + query, headers=headers or {})
            response = client.getresponse()
            return response.status, response.headers, response.read()
        finally:
            client.close()

    @contextmanager
    def controller(self, query="", headers=None, welcome=None):
        with ThreadPoolExecutor(max_workers=1) as executor:
            response = executor.submit(self.request, query, headers)
            with self.producer.accept()[0] as peer:
                peer.settimeout(3)
                opcode, body = webui.read_frame(peer)
                self.assertEqual(opcode, webui.REQ_HELLO)
                self.assertEqual(json.loads(body)["role"], "controller")
                if welcome is None:
                    welcome = {"features": ["wallpaper-screenshot-v1"]}
                peer.sendall(webui.encode_json_frame(webui.EVT_WELCOME, welcome))
                yield peer, response

    def read_request(self, peer):
        opcode, body = webui.read_frame(peer)
        self.assertEqual(opcode, webui.REQ_CONTROL)
        control = webui.decode_control(body)
        self.assertEqual(control["opcode"], webui.CONTROL_GET_SCREENSHOT)
        return control["payload"]

    def reply(self, peer, payload, fds=(), opcode=webui.CONTROL_SCREENSHOT):
        body = json.dumps(payload).encode()
        frame = webui.encode_frame(webui.EVT_CONTROL, webui.pack_control_header(opcode, 0, len(body)) + body)
        # The first read may return just one byte along with SCM_RIGHTS.
        socket.send_fds(peer, [frame[:1]], fds)
        peer.sendall(frame[1:])

    def test_download(self):
        png = png_bytes()
        self.assertGreater(len(png), webui.MAX_BODY_BYTES)
        origin = "http://%s:%s" % self.http.server_address
        for key in (None, "显示器 2 + DP&1"):
            query = "" if key is None else "?" + urllib.parse.urlencode({"displayKey": key})
            headers = {} if key is None else {"Origin": origin, "Sec-Fetch-Site": "same-origin"}
            with self.subTest(key=key), self.controller(query, headers) as (peer, response):
                request = self.read_request(peer)
                if key is None:
                    self.assertNotIn("displayKey", request)
                else:
                    self.assertEqual(request["displayKey"], key)
                with tempfile.TemporaryFile() as image:
                    image.write(png)
                    image.seek(0)
                    self.reply(peer, {**request, "displayKey": key or "DP-1", "width": 256, "height": 64},
                               [image.fileno()])
                status, headers, body = response.result()
                self.assertEqual(status, 200)
                self.assertEqual(headers["Content-Type"], "image/png")
                self.assertEqual(headers.get_filename(), "vivid-wallpaper.png")
                self.assertIn("no-store", headers["Cache-Control"])
                self.assertEqual(int(headers["Content-Length"]), len(png))
                self.assertEqual(body, png)

    def test_producer_errors(self):
        for code, expected in ((webui.ERR_CONTROL_INVALID, 400), (webui.ERR_OUTPUT_REJECTED, 404),
                               (webui.ERR_CONTROL_NO_FRAME, 409), (webui.ERR_CONTROL_SCREENSHOT_BUSY, 429)):
            with self.subTest(code=code), self.controller() as (peer, response):
                self.reply(peer, {**self.read_request(peer), "code": code}, opcode=webui.CONTROL_ERROR)
                status, _, body = response.result()
                self.assertEqual(status, expected)
                self.assertFalse(json.loads(body)["ok"])

    def test_wrong_display(self):
        with self.controller("?displayKey=DP-1") as (peer, response), tempfile.TemporaryFile() as image:
            image.write(png_bytes())
            image.seek(0)
            self.reply(peer, {**self.read_request(peer), "displayKey": "DP-2"}, [image.fileno()])
            self.assertEqual(response.result()[0], 502)

    def test_unsupported_producer(self):
        for welcome in ({}, {"features": None}, ["invalid"]):
            with self.subTest(welcome=welcome), self.controller(welcome=welcome) as (peer, response):
                self.assertEqual(response.result()[0], 502)
                self.assertEqual(peer.recv(1), b"")

    def test_bad_reply_closes_descriptors(self):
        for payload, count in (({}, 1), ([], 1), ({"requestId": 1}, 0), ({"requestId": 1}, 3),
                               ({"requestId": 1}, 1)):
            with self.subTest(payload=payload, count=count), self.controller() as (peer, response):
                self.read_request(peer)
                read, write = os.pipe2(os.O_CLOEXEC | os.O_NONBLOCK)
                try:
                    self.reply(peer, payload, [write] * count)
                finally:
                    os.close(write)
                with os.fdopen(read, "rb", buffering=0) as pipe:
                    self.assertEqual(response.result()[0], 502)
                    self.assertEqual(pipe.read(1), b"")

    def test_invalid_requests_never_reach_producer(self):
        for query in ("?displayKey=", "?displayKey=%00", "?displayKey=a&displayKey=b", "?path=target.png"):
            self.assertEqual(self.request(query)[0], 400)
        for headers in ({"Origin": "http://example.org"}, {"Sec-Fetch-Site": "cross-site"},
                        {"Host": "example.org"}):
            self.assertEqual(self.request(headers=headers)[0], 403)
        self.assertEqual(self.request(post={"opcode": webui.CONTROL_GET_SCREENSHOT})[0], 400)
