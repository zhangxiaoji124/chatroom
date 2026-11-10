#!/usr/bin/env python3
"""Verify live and post-restart recovery of durable cluster deliveries."""

import json
import os
from contextlib import closing
from pathlib import Path
import re
import shutil
import socket
import sqlite3
import subprocess
import tempfile
import time
import urllib.request


ROOT = Path(__file__).resolve().parents[1]
TOKEN = "ci-cluster-token-2026"


def free_port():
    with socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        return listener.getsockname()[1]


def wait_healthy(port):
    url = f"http://127.0.0.1:{port}/api/health"
    for _ in range(80):
        try:
            with urllib.request.urlopen(url, timeout=1) as response:
                if response.status == 200:
                    return
        except OSError:
            pass
        time.sleep(0.05)
    raise AssertionError(f"node on port {port} did not become healthy")


def metric(port, outcome):
    with urllib.request.urlopen(f"http://127.0.0.1:{port}/api/metrics", timeout=2) as response:
        body = response.read().decode("utf-8")
    pattern = rf'^chatroom_cluster_deliveries_total\{{outcome="{outcome}"\}} (\d+)$'
    match = re.search(pattern, body, re.MULTILINE)
    if not match:
        raise AssertionError(f"missing cluster metric for {outcome}")
    return int(match.group(1))


def gauge(port, name):
    with urllib.request.urlopen(f"http://127.0.0.1:{port}/api/metrics", timeout=2) as response:
        body = response.read().decode("utf-8")
    match = re.search(rf"^{re.escape(name)} (\d+)$", body, re.MULTILINE)
    if not match:
        raise AssertionError(f"missing gauge {name}")
    return int(match.group(1))


def start_node(server, cwd, port, node_id, peer=None):
    command = [str(server), "--port", str(port), "--node-id", node_id]
    if peer:
        command.extend(["--peer", peer])
    env = os.environ.copy()
    env["CHATROOM_ADMIN_TOKEN"] = TOKEN
    env["CHATROOM_CLUSTER_TOKEN"] = TOKEN
    env.pop("DEEPSEEK_API_KEY", None)
    return subprocess.Popen(
        command,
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
    with tempfile.TemporaryDirectory(prefix="chatroom-cluster-retry-") as temporary:
        root = Path(temporary)
        source_dir = root / "source"
        peer_dir = root / "peer"
        for directory in (source_dir, peer_dir):
            directory.mkdir()
            shutil.copytree(ROOT / "web", directory / "web")

        try:
            source = start_node(
                server, source_dir, source_port, "retry-source",
                f"127.0.0.1:{peer_port}",
            )
            wait_healthy(source_port)

            request = urllib.request.Request(
                f"http://127.0.0.1:{source_port}/api/admin/broadcast",
                data=json.dumps({"message": "retry-test"}).encode("utf-8"),
                headers={"Content-Type": "application/json", "X-Admin-Token": TOKEN},
            )
            with urllib.request.urlopen(request, timeout=2) as response:
                assert response.status == 200

            failure_deadline = time.monotonic() + 5
            while metric(source_port, "failed") == 0 and time.monotonic() < failure_deadline:
                time.sleep(0.02)
            assert metric(source_port, "retry") == 2
            assert metric(source_port, "failed") == 1
            assert gauge(source_port, "chatroom_cluster_outbox_pending") == 1

            # 不重启发送端：对端恢复后，长退避队列应自动投递。
            peer = start_node(server, peer_dir, peer_port, "retry-peer")
            wait_healthy(peer_port)
            delivery_deadline = time.monotonic() + 5
            while metric(source_port, "delivered") == 0 and time.monotonic() < delivery_deadline:
                time.sleep(0.05)
            assert metric(source_port, "delivered") == 1
            assert gauge(source_port, "chatroom_cluster_outbox_pending") == 0

            # 再制造一条失败事件，验证进程重启后仍可恢复。
            stop_process(peer)
            peer = None
            restart_request = urllib.request.Request(
                f"http://127.0.0.1:{source_port}/api/admin/broadcast",
                data=json.dumps({"message": "restart-recovery-test"}).encode("utf-8"),
                headers={"Content-Type": "application/json", "X-Admin-Token": TOKEN},
            )
            with urllib.request.urlopen(restart_request, timeout=2) as response:
                assert response.status == 200
            second_failure_deadline = time.monotonic() + 5
            while metric(source_port, "failed") < 2 and time.monotonic() < second_failure_deadline:
                time.sleep(0.02)
            assert metric(source_port, "failed") >= 2
            assert gauge(source_port, "chatroom_cluster_outbox_pending") == 1

            stop_process(source)
            source = None
            database = source_dir / "data" / "chatroom.db"
            with closing(sqlite3.connect(database)) as connection:
                assert connection.execute("SELECT COUNT(*) FROM cluster_outbox").fetchone()[0] == 1

            peer = start_node(server, peer_dir, peer_port, "retry-peer")
            wait_healthy(peer_port)

            source = start_node(
                server, source_dir, source_port, "retry-source",
                f"127.0.0.1:{peer_port}",
            )
            wait_healthy(source_port)

            delivery_deadline = time.monotonic() + 5
            while metric(source_port, "delivered") == 0 and time.monotonic() < delivery_deadline:
                time.sleep(0.05)

            assert metric(source_port, "delivered") == 1
            assert metric(source_port, "failed") == 0
            assert gauge(source_port, "chatroom_cluster_outbox_pending") == 0
            print("durable outbox test passed: live recovery and restart recovery both delivered")
        finally:
            stop_process(peer)
            stop_process(source)


if __name__ == "__main__":
    main()
