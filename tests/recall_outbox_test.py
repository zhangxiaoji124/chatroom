#!/usr/bin/env python3
"""Verify that recall state and its cluster Outbox remain atomic during outage."""

import json
import os
from pathlib import Path
import base64
import shutil
import socket
import struct
import subprocess
import tempfile
import time
import urllib.request


ROOT = Path(__file__).resolve().parents[1]
TOKEN = "ci-cluster-token-2026"


class SimpleWebSocket:
    def __init__(self, port):
        self.socket = socket.create_connection(("127.0.0.1", port), timeout=3)
        key = base64.b64encode(os.urandom(16)).decode("ascii")
        request = (
            "GET /ws HTTP/1.1\r\n"
            f"Host: 127.0.0.1:{port}\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            f"Sec-WebSocket-Key: {key}\r\n"
            "Sec-WebSocket-Version: 13\r\n\r\n"
        )
        self.socket.sendall(request.encode("ascii"))
        response = b""
        while b"\r\n\r\n" not in response:
            chunk = self.socket.recv(1024)
            if not chunk:
                raise RuntimeError("WebSocket connection closed during handshake")
            response += chunk
        if b"101 Switching Protocols" not in response:
            raise RuntimeError(f"WebSocket handshake failed: {response!r}")

    def settimeout(self, timeout):
        self.socket.settimeout(timeout)

    def _read_exact(self, length):
        data = b""
        while len(data) < length:
            chunk = self.socket.recv(length - len(data))
            if not chunk:
                raise ConnectionError("WebSocket connection closed")
            data += chunk
        return data

    def send(self, text):
        payload = text.encode("utf-8")
        header = bytearray([0x81])
        if len(payload) <= 125:
            header.append(0x80 | len(payload))
        elif len(payload) <= 65535:
            header.append(0x80 | 126)
            header.extend(struct.pack("!H", len(payload)))
        else:
            header.append(0x80 | 127)
            header.extend(struct.pack("!Q", len(payload)))
        mask = os.urandom(4)
        header.extend(mask)
        header.extend(byte ^ mask[index % 4] for index, byte in enumerate(payload))
        self.socket.sendall(header)

    def recv(self):
        first, second = self._read_exact(2)
        opcode = first & 0x0F
        length = second & 0x7F
        if length == 126:
            length = struct.unpack("!H", self._read_exact(2))[0]
        elif length == 127:
            length = struct.unpack("!Q", self._read_exact(8))[0]
        if second & 0x80:
            mask = self._read_exact(4)
        else:
            mask = None
        payload = self._read_exact(length)
        if mask is not None:
            payload = bytes(byte ^ mask[index % 4] for index, byte in enumerate(payload))
        if opcode == 0x8:
            raise ConnectionError("WebSocket peer closed connection")
        return payload.decode("utf-8")

    def close(self):
        try:
            self.socket.close()
        except OSError:
            pass


def free_port():
    with socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        return listener.getsockname()[1]


def wait_healthy(port):
    for _ in range(100):
        try:
            with urllib.request.urlopen(
                f"http://127.0.0.1:{port}/api/health", timeout=1
            ) as response:
                if response.status == 200:
                    return
        except OSError:
            pass
        time.sleep(0.05)
    raise AssertionError(f"node on port {port} did not become healthy")


def health(port):
    with urllib.request.urlopen(
        f"http://127.0.0.1:{port}/api/health", timeout=2
    ) as response:
        return json.loads(response.read().decode("utf-8"))


def history(port):
    with urllib.request.urlopen(
        f"http://127.0.0.1:{port}/api/history?channel=global&limit=20", timeout=2
    ) as response:
        return json.loads(response.read().decode("utf-8"))


def start_node(server, cwd, port, node_id, peer_port):
    env = os.environ.copy()
    env["CHATROOM_ADMIN_TOKEN"] = TOKEN
    env["CHATROOM_CLUSTER_TOKEN"] = TOKEN
    env.pop("DEEPSEEK_API_KEY", None)
    return subprocess.Popen(
        [
            str(server), "--port", str(port), "--node-id", node_id,
            "--peer", f"127.0.0.1:{peer_port}",
        ],
        cwd=cwd,
        env=env,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )


def stop_process(process):
    if process is None or process.poll() is not None:
        return
    process.terminate()
    try:
        process.wait(timeout=5)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait(timeout=5)


def login(port, nickname):
    ws = SimpleWebSocket(port)
    ws.send(json.dumps({"type": "login", "nickname": nickname}))
    response = json.loads(ws.recv())
    assert response.get("type") == "login_success", response
    return ws


def recv_until(ws, predicate, timeout=4):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        ws.settimeout(max(0.05, deadline - time.monotonic()))
        try:
            frame = json.loads(ws.recv())
        except (socket.timeout, OSError):
            return None
        if predicate(frame):
            return frame
    return None


def main():
    suffix = ".exe" if os.name == "nt" else ""
    server = ROOT / "build" / f"chatroom_server_v2{suffix}"
    if not server.exists():
        raise SystemExit(f"server binary not found: {server}")

    source_port = free_port()
    peer_port = free_port()
    while peer_port == source_port:
        peer_port = free_port()

    source = None
    peer = None
    alice = None
    bob = None
    with tempfile.TemporaryDirectory(prefix="chatroom-recall-outbox-") as temporary:
        root = Path(temporary)
        source_dir = root / "source"
        peer_dir = root / "peer"
        for directory in (source_dir, peer_dir):
            directory.mkdir()
            shutil.copytree(ROOT / "web", directory / "web")

        try:
            source = start_node(server, source_dir, source_port, "recall-source", peer_port)
            peer = start_node(server, peer_dir, peer_port, "recall-peer", source_port)
            wait_healthy(source_port)
            wait_healthy(peer_port)

            alice = login(source_port, "RecallAlice")
            bob = login(peer_port, "RecallBob")
            message_id = f"recall_outbox_{int(time.time() * 1000)}"
            alice.send(json.dumps({
                "type": "chat",
                "text": "must converge after peer outage",
                "msg_id": message_id,
            }))
            assert recv_until(
                bob, lambda frame: frame.get("msg_id") == message_id
            ) is not None
            delivery_deadline = time.monotonic() + 3
            while (
                health(source_port)["cluster_outbox_pending"] != 0
                and time.monotonic() < delivery_deadline
            ):
                time.sleep(0.02)
            assert health(source_port)["cluster_outbox_pending"] == 0

            bob.close()
            bob = None
            stop_process(peer)
            peer = None

            alice.send(json.dumps({"type": "recall", "msg_id": message_id}))
            local_recall = recv_until(
                alice,
                lambda frame: frame.get("type") == "recall"
                and frame.get("msg_id") == message_id,
            )
            assert local_recall is not None
            assert health(source_port)["cluster_outbox_pending"] == 1

            peer = start_node(server, peer_dir, peer_port, "recall-peer", source_port)
            wait_healthy(peer_port)
            deadline = time.monotonic() + 8
            while (
                health(source_port)["cluster_outbox_pending"] != 0
                and time.monotonic() < deadline
            ):
                time.sleep(0.05)
            assert health(source_port)["cluster_outbox_pending"] == 0

            peer_message = next(
                (item for item in history(peer_port) if item.get("msg_id") == message_id),
                None,
            )
            assert peer_message is not None
            assert peer_message.get("type") == "recall", peer_message
            print("recall outbox test passed: peer converged after outage")
        finally:
            if alice is not None:
                alice.close()
            if bob is not None:
                bob.close()
            stop_process(peer)
            stop_process(source)


if __name__ == "__main__":
    main()
