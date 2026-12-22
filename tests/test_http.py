# SPDX-License-Identifier: GPL-3.0-or-later
import contextlib
import http.client
import json
import socket
import subprocess
import threading
import unittest
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HOST = "127.0.0.1"
SERVER = Path(__file__).resolve().parents[1] / "build/dwarf-mini-alpaca"


def port(kind):
    with socket.socket(type=kind) as sock:
        sock.bind((HOST, 0))
        return sock.getsockname()[1]


def api(address, path, body=None):
    with contextlib.closing(http.client.HTTPConnection(*address, timeout=6)) as client:
        client.request("GET" if body is None else "PUT", "/api/v1/" + path,
                       body, {"Content-Type": "application/x-www-form-urlencoded"})
        response = client.getresponse()
        if response.status != 200:
            raise AssertionError(response.status)
        return json.load(response)


@contextlib.contextmanager
def server(*args):
    address = HOST, port(socket.SOCK_STREAM)
    discovery = port(socket.SOCK_DGRAM)
    with subprocess.Popen([SERVER, "--simulate", "--bind", HOST, "--port", str(address[1]),
                           "--discovery-port", str(discovery), *args], stderr=subprocess.PIPE) as proc:
        try:
            if not any(b"Native Alpaca" in line for line in proc.stderr):
                raise RuntimeError("server failed to start")
            yield address, discovery
        finally:
            proc.terminate()


class HttpTests(unittest.TestCase):
    def test_queue_and_discovery(self):
        with server() as (address, discovery), contextlib.ExitStack() as stack:
            idle = [stack.enter_context(socket.create_connection(address, 4)) for _ in range(8)]
            request = b"GET /api/v1/camera/0/name HTTP/1.1\r\nHost: test\r\n\r\n"
            pending = [stack.enter_context(socket.create_connection(address, 4)) for _ in range(3)]
            for sock in pending:
                sock.sendall(request)
            with socket.socket(type=socket.SOCK_DGRAM) as udp:
                udp.settimeout(.5)
                udp.sendto(b"alpacadiscovery1", (HOST, discovery))
                self.assertEqual(json.loads(udp.recv(128)), {"AlpacaPort": address[1]})
            pending[0].settimeout(.1)
            with self.assertRaises(socket.timeout):
                pending[0].recv(1)
            for sock in idle[:3]:
                sock.close()
            for sock in pending:
                sock.settimeout(2)
                with http.client.HTTPResponse(sock) as response:
                    response.begin()
                    self.assertEqual(json.load(response)["ErrorNumber"], 0)

    def test_first_byte_deadline(self):
        with server() as (address, _), socket.create_connection(address, 2) as idle, \
                socket.create_connection(address, 3) as active:
            active.sendall(b"G")
            self.assertTrue(idle.recv(256))
            active.sendall(b"ET /api/v1/camera/0/name HTTP/1.1\r\nHost: test\r\n\r\n")
            self.assertIn(b"200 OK", active.recv(256))

    def test_parallel(self):
        with server() as (address, _), ThreadPoolExecutor(16) as pool:
            barrier = threading.Barrier(16, timeout=5)

            def poll(i):
                barrier.wait()
                for j in range(50):
                    tx = 50*i+j+1
                    reply = api(address, f"camera/0/name?ClientTransactionID={tx}")
                    self.assertEqual(reply["ClientTransactionID"], tx)
                    self.assertGreater(reply["ServerTransactionID"], 0)
                    self.assertEqual(reply["ErrorNumber"], 0)
                    self.assertEqual(reply["ErrorMessage"], "")
                    self.assertTrue(reply["Value"])

            list(pool.map(poll, range(16)))
