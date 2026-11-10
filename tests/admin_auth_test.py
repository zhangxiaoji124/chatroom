#!/usr/bin/env python3
"""Black-box verification for CHATROOM_ADMIN_TOKEN protection."""

import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import tempfile
import time
import urllib.error
import urllib.request


ROOT = Path(__file__).resolve().parents[1]
TOKEN = "ci-admin-token-2026"
CLUSTER_TOKEN = "ci-cluster-token-2026"


def free_port():
    with socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        return listener.getsockname()[1]


def request_status(url, headers=None):
    request = urllib.request.Request(url, headers=headers or {})
    try:
        with urllib.request.urlopen(request, timeout=2) as response:
            return response.status, response.read()
    except urllib.error.HTTPError as error:
        return error.code, error.read()


def main():
    suffix = ".exe" if os.name == "nt" else ""
    server = ROOT / "build" / f"chatroom_server_v2{suffix}"
    if not server.exists():
        raise SystemExit(f"server binary not found: {server}")

    port = free_port()
    env = os.environ.copy()
    env["CHATROOM_ADMIN_TOKEN"] = TOKEN
    env["CHATROOM_CLUSTER_TOKEN"] = CLUSTER_TOKEN
    env.pop("DEEPSEEK_API_KEY", None)

    with tempfile.TemporaryDirectory(prefix="chatroom-admin-auth-") as temporary:
        workdir = Path(temporary)
        shutil.copytree(ROOT / "web", workdir / "web")
        process = subprocess.Popen(
            [str(server), "--port", str(port), "--node-id", "admin-auth-test"],
            cwd=workdir,
            env=env,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        try:
            health_url = f"http://127.0.0.1:{port}/api/health"
            for _ in range(50):
                try:
                    status, body = request_status(health_url)
                    if status == 200:
                        assert json.loads(body)["database_schema_version"] == 7
                        break
                except OSError:
                    pass
                time.sleep(0.1)
            else:
                raise AssertionError("server did not become healthy")

            admin_url = f"http://127.0.0.1:{port}/api/admin/stats"
            assert request_status(admin_url)[0] == 401
            assert request_status(admin_url, {"X-Admin-Token": "wrong"})[0] == 401
            assert request_status(admin_url, {"X-Admin-Token": TOKEN})[0] == 200
            assert request_status(admin_url, {"Authorization": f"Bearer {TOKEN}"})[0] == 200

            event_body = json.dumps({
                "event_id": "auth-test-event",
                "origin_node_id": "auth-test-origin",
                "type": "broadcast",
                "data": {"type": "system", "msg": "auth-test"},
            }).encode("utf-8")
            cluster_url = f"http://127.0.0.1:{port}/api/cluster/event"
            unauthenticated = urllib.request.Request(
                cluster_url, data=event_body, headers={"Content-Type": "application/json"})
            authenticated = urllib.request.Request(
                cluster_url,
                data=event_body,
                headers={"Content-Type": "application/json", "X-Cluster-Token": CLUSTER_TOKEN},
            )
            try:
                urllib.request.urlopen(unauthenticated, timeout=2)
                raise AssertionError("cluster endpoint accepted a missing token")
            except urllib.error.HTTPError as error:
                assert error.code == 401
            with urllib.request.urlopen(authenticated, timeout=2) as response:
                assert response.status == 200

            print("admin and cluster auth tests passed: missing/wrong=401 valid=200")
        finally:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=5)


if __name__ == "__main__":
    main()
