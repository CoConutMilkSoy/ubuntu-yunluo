# SPDX-License-Identifier: GPL-3.0-only
"""Exercise the real C validator and the loopback API without any SSH session."""
from copy import deepcopy
from http.client import HTTPConnection
import json
from pathlib import Path
import secrets
import tempfile
import threading
import unittest
from unittest.mock import patch

from server import (ASSETS, HERE, Handler, Tablet, ThreadingHTTPServer, Tuner, decode,
                    digest, encode, local_camera)
from install import NAMES, archive


class TunerTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        work = tempfile.TemporaryDirectory()
        cls.addClassCleanup(work.cleanup)
        cls.temp = Path(work.name)
        cls.tablet = Tablet("offline", None, None, cls.temp)
        cls.tuner = Tuner(*local_camera(cls.temp), cls.tablet)
        cls.server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        cls.server.tuner = cls.tuner
        cls.server.token = secrets.token_urlsafe(32)
        threading.Thread(target=cls.server.serve_forever, daemon=True).start()
        cls.addClassCleanup(cls.server.server_close)
        cls.addClassCleanup(cls.server.shutdown)

    def request(self, path, data=None, **extra):
        connection = HTTPConnection("127.0.0.1", self.server.server_port, timeout=8)
        headers = {"X-IQ-Session": self.server.token, "Content-Type": "application/json"}
        headers.update(extra)
        try:
            connection.request("GET" if data is None else "POST", path, data, headers)
            response = connection.getresponse()
            return response.status, response.read()
        finally:
            connection.close()

    def test_ui(self):
        for route, (name, _) in ASSETS.items():
            code, body = self.request(route)
            self.assertEqual(code, 200)
            self.assertEqual(body, (HERE / "web" / name).read_bytes())
        self.assertEqual(self.request("/../server.py")[0], 404)
        self.assertEqual(self.request("/session", Host="example.org")[0], 403)
        self.assertEqual(self.request("/api", b"{}", Origin="https://example.org")[0], 403)
        for url in ("/api", "/preview"):
            self.assertEqual(self.request(url, b"{}", **{"X-IQ-Session": "invalid"})[0], 403)
        self.assertEqual(self.request("/api", b"{}", **{"Content-Type": "text/plain"})[0], 415)

    def test_profiles(self):
        code, body = self.request("/api", encode({"action": "init"}))
        self.assertEqual(code, 200)
        result = decode(body)
        self.assertEqual(set(result["sensors"]), {"gc08a3", "hi846"})
        self.assertEqual(len(result["fields"]["derived"]), 53)
        for name, doc in result["sensors"].items():
            self.assertEqual(len(doc["ae"]["curve"]["exp_level_us"]), 6)
            self.assertEqual(len(doc["ae"]["curve"]["setpoint_q8"]), 6)
            payload = {"sensor": name, "action": "parse", "text": json.dumps(doc, indent=2)}
            code, body = self.request("/api", encode(payload))
            self.assertEqual(code, 200)
            self.assertEqual(decode(body)["digest"], digest(doc))
            payload["sensor"] = "hi846" if name == "gc08a3" else "gc08a3"
            self.assertEqual(self.request("/api", encode(payload))[0], 400)

    def test_invalid_input(self):
        for raw in (b"[]", b'{"x":1,"x":2}', b'{"x":NaN}', b'{"x":Infinity}'):
            self.assertRaises(ValueError, decode, raw)
        for bad in ('{"x":0,"x":1}', '{"x":NaN}', "{}", "null"):
            self.assertEqual(self.request("/api", encode({"action": "parse", "text": bad}))[0], 400)
        doc = deepcopy(self.tuner.factory["hi846"])
        doc["ae"]["curve"]["exp_level_us"][1] = doc["ae"]["curve"]["exp_level_us"][0]
        payload = {"sensor": "hi846", "action": "validate", "document": doc}
        with self.assertRaisesRegex(ValueError, "ae"):
            self.tuner.api(payload)
        doc = deepcopy(self.tuner.factory["hi846"])
        doc["gamma"][10] = 99999
        payload = {"action": "deploy", "sensor": "hi846", "document": doc,
                   "expected": "0" * 64, "confirm": "deploy"}
        with patch.object(self.tablet, "send") as send:
            with self.assertRaisesRegex(ValueError, "gamma"):
                self.tuner.api(payload)
            send.assert_not_called()

    def test_publication(self):
        doc = self.tuner.factory["gc08a3"]
        payload = {"action": "deploy", "sensor": "gc08a3", "document": doc, "expected": "1" * 64}
        with patch.object(self.tablet, "send") as send:
            self.assertRaises(ValueError, self.tuner.api, payload)
            send.assert_not_called()
            payload["confirm"] = "deploy"
            send.side_effect = [{"digest": digest(doc)},
                                {"digest": "f" * 64, "document": doc}]
            self.assertRaisesRegex(ValueError, "回读", self.tuner.api, payload)
            self.assertEqual(send.call_count, 2)
        self.assertRaises(ValueError, self.tuner.api, {"action": "status"})

    def test_destination(self):
        for target in ("-oOption", "name@host --extra", "host;echo", "../ssh", "user@"):
            self.assertRaises(ValueError, Tablet, target, None, None, self.temp)
        self.assertRaises(ValueError, Tablet, "yunluo", None, 65536, self.temp)
        self.assertEqual(archive(HERE), archive(HERE))
        self.assertEqual(set(NAMES), {"run.sh", "server.py", "install.py", "board.py"} |
                         {"web/" + item[0] for item in ASSETS.values()})


if __name__ == "__main__":
    unittest.main()
