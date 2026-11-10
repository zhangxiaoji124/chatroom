#!/usr/bin/env python3
"""Black-box verification for PostgreSQL event journal and Redis Stream."""

import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import tempfile
import time
import urllib.request

from recall_outbox_test import SimpleWebSocket


ROOT = Path(__file__).resolve().parents[1]
TOKEN = "distributed-backends-test-token"


def free_port():
    with socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        return listener.getsockname()[1]


def get_health(port):
    with urllib.request.urlopen(
        f"http://127.0.0.1:{port}/api/health", timeout=2
    ) as response:
        return json.loads(response.read().decode("utf-8"))


def wait_dependencies(port):
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        try:
            health = get_health(port)
            if health["postgres"]["ready"] and health["redis"]["ready"]:
                return
        except OSError:
            pass
        time.sleep(0.1)
    raise AssertionError("PostgreSQL/Redis did not become ready")


def post_json(port, path, body, headers=None):
    request_headers = {"Content-Type": "application/json"}
    if headers:
        request_headers.update(headers)
    request = urllib.request.Request(
        f"http://127.0.0.1:{port}{path}",
        data=json.dumps(body).encode("utf-8"),
        headers=request_headers,
        method="POST",
    )
    with urllib.request.urlopen(request, timeout=3) as response:
        return json.loads(response.read().decode("utf-8"))


def query_count(command):
    result = subprocess.run(command, check=True, capture_output=True, text=True)
    return int(result.stdout.strip())


def main():
    dsn = os.environ.get("CHATROOM_POSTGRES_DSN", "")
    redis_host = os.environ.get("CHATROOM_REDIS_HOST", "")
    redis_port = os.environ.get("CHATROOM_REDIS_PORT", "6379")
    if not dsn or not redis_host:
        raise SystemExit("CHATROOM_POSTGRES_DSN and CHATROOM_REDIS_HOST are required")

    suffix = ".exe" if os.name == "nt" else ""
    server = ROOT / "build" / f"chatroom_server_v2{suffix}"
    if not server.exists():
        raise SystemExit(f"server binary not found: {server}")

    port = free_port()
    process = None
    second_process = None
    first_socket = None
    second_socket = None
    with tempfile.TemporaryDirectory(prefix="chatroom-distributed-backends-") as temporary:
        workdir = Path(temporary) / "node1"
        second_workdir = Path(temporary) / "node2"
        workdir.mkdir()
        second_workdir.mkdir()
        shutil.copytree(ROOT / "web", workdir / "web")
        shutil.copytree(ROOT / "web", second_workdir / "web")
        second_port = free_port()
        env = os.environ.copy()
        env["CHATROOM_ADMIN_TOKEN"] = TOKEN
        env["CHATROOM_CLUSTER_TOKEN"] = TOKEN
        process = subprocess.Popen(
            [str(server), "--port", str(port), "--node-id", "backend-test-node"],
            cwd=workdir,
            env=env,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        second_process = subprocess.Popen(
            [str(server), "--port", str(second_port), "--node-id", "backend-test-node-2"],
            cwd=second_workdir,
            env=env,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        try:
            wait_dependencies(port)
            wait_dependencies(second_port)

            # 改密必须撤销 Redis 中该用户的所有共享会话。
            account_user = f"RedisSessionResetUser_{int(time.time() * 1000)}"
            registration_socket = SimpleWebSocket(port)
            registration_socket.send(json.dumps({
                "type": "register",
                "username": account_user,
                "password": "session-password-123",
            }))
            registration = json.loads(registration_socket.recv())
            assert registration["type"] == "register_success"
            assert registration["session_ready"] is True
            post_json(port, "/api/auth/reset_password", {
                "username": account_user,
                "recovery_key": registration["recovery_key"],
                "new_password": "session-password-456",
            })
            revoked_socket = SimpleWebSocket(second_port)
            revoked_socket.send(json.dumps({
                "type": "auth_token",
                "token": registration["token"],
            }))
            assert json.loads(revoked_socket.recv())["type"] == "error"
            revoked_socket.close()
            registration_socket.close()

            # 账号在 node1 注册并改密后，node2 必须从 PostgreSQL 读取并登录。
            account_login_deadline = time.monotonic() + 5
            cross_node_login = {}
            while time.monotonic() < account_login_deadline:
                cross_node_account_socket = SimpleWebSocket(second_port)
                cross_node_account_socket.send(json.dumps({
                    "type": "login",
                    "nickname": account_user,
                    "password": "session-password-456",
                }))
                cross_node_login = json.loads(cross_node_account_socket.recv())
                if cross_node_login.get("type") == "login_success":
                    break
                cross_node_account_socket.close()
                time.sleep(0.1)
            assert cross_node_login["type"] == "login_success"
            cross_node_account_socket.close()

            # 删除写入 PostgreSQL Tombstone，已缓存该账号的 node2 也不能复活它。
            post_json(
                port,
                "/api/admin/delete_user",
                {"username": account_user},
                {"Authorization": f"Bearer {TOKEN}"},
            )
            deleted_account_socket = SimpleWebSocket(second_port)
            deleted_account_socket.send(json.dumps({
                "type": "login",
                "nickname": account_user,
                "password": "session-password-456",
            }))
            assert json.loads(deleted_account_socket.recv())["type"] == "error"
            deleted_account_socket.close()

            # Redis SET NX lease must prevent the same nickname on two nodes.
            first_socket = SimpleWebSocket(port)
            first_socket.send(json.dumps({"type": "login", "nickname": "RedisLeaseUser"}))
            first_login = json.loads(first_socket.recv())
            assert first_login["type"] == "login_success"
            shared_token = first_login["token"]
            assert shared_token
            second_socket = SimpleWebSocket(second_port)
            second_socket.send(json.dumps({"type": "login", "nickname": "RedisLeaseUser"}))
            assert json.loads(second_socket.recv())["type"] == "error"
            second_socket.close()
            second_socket = None

            # Token 由 node1 签发；释放 Presence 后必须能在 node2 上验证。
            first_socket.close()
            first_socket = None
            session_deadline = time.monotonic() + 5
            second_login = {}
            while time.monotonic() < session_deadline:
                second_socket = SimpleWebSocket(second_port)
                second_socket.send(json.dumps({"type": "auth_token", "token": shared_token}))
                second_login = json.loads(second_socket.recv())
                if second_login.get("type") == "login_success":
                    break
                second_socket.close()
                second_socket = None
                time.sleep(0.1)
            assert second_login["type"] == "login_success"
            assert second_login["nickname"] == "RedisLeaseUser"

            message_id = f"distributed_backend_{int(time.time() * 1000)}"
            second_socket.send(json.dumps({
                "type": "chat",
                "text": "distributed database projection",
                "msg_id": message_id,
            }))

            deadline = time.monotonic() + 10
            postgres_count = 0
            redis_count = 0
            while time.monotonic() < deadline:
                postgres_count = query_count([
                    "psql", dsn, "-Atc",
                    "SELECT COUNT(*) FROM chatroom_messages "
                    f"WHERE msg_id = '{message_id}' AND is_recalled = FALSE;",
                ])
                redis_count = query_count([
                    "redis-cli", "-h", redis_host, "-p", redis_port,
                    "XLEN", "chatroom:events",
                ])
                if postgres_count >= 1 and redis_count >= 1:
                    break
                time.sleep(0.1)

            assert postgres_count >= 1
            assert redis_count >= 1

            second_socket.send(json.dumps({"type": "recall", "msg_id": message_id}))
            recall_deadline = time.monotonic() + 10
            recalled_count = 0
            while time.monotonic() < recall_deadline:
                recalled_count = query_count([
                    "psql", dsn, "-Atc",
                    "SELECT COUNT(*) FROM chatroom_messages "
                    f"WHERE msg_id = '{message_id}' AND is_recalled = TRUE "
                    "AND message_type = 'recall';",
                ])
                if recalled_count == 1:
                    break
                time.sleep(0.1)
            assert recalled_count == 1
            assert get_health(port)["cluster_outbox_pending"] == 0
            print("distributed backend test passed: PostgreSQL projection, Redis Stream, presence lease and cross-node session")
        finally:
            if first_socket is not None:
                first_socket.close()
            if second_socket is not None:
                second_socket.close()
            if second_process is not None and second_process.poll() is None:
                second_process.terminate()
                try:
                    second_process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    second_process.kill()
                    second_process.wait(timeout=5)
            if process is not None and process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait(timeout=5)


if __name__ == "__main__":
    main()
