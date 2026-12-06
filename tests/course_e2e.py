"""Course acceptance checks against an isolated server and a loopback model fixture."""

import argparse
from contextlib import ExitStack, closing
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import queue
import socket
import sqlite3
import struct
import subprocess
import sys
import tempfile
import threading
import time
from urllib.error import URLError
from urllib.request import urlopen

from websockets.sync.client import connect

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.tcp_client import MAX_REQUEST, encode_frame, read_frame


def free_port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def wait_for_http(process, port):
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline and process.poll() is None:
        try:
            with urlopen(f"http://127.0.0.1:{port}/api/status", timeout=0.5) as response:
                if json.load(response)["status"] == "ok":
                    return
        except (URLError, TimeoutError, ConnectionError):
            time.sleep(0.1)
    raise AssertionError(f"HTTP startup failed, exit code {process.poll()}")


class Peer:
    def __init__(self, sock, native=True):
        self.sock = sock
        self.native = native

    def send(self, kind, **fields):
        frame = {"type": kind, **fields}
        if self.native:
            self.sock.sendall(encode_frame(frame))
        else:
            self.sock.send(json.dumps(frame))

    def expect(self, timeout=4, **fields):
        stop = time.monotonic() + timeout
        seen = []
        try:
            while (remaining := stop - time.monotonic()) > 0:
                if self.native:
                    self.sock.settimeout(remaining)
                    frame = read_frame(self.sock)
                else:
                    frame = json.loads(self.sock.recv(timeout=remaining))
                if frame is None:
                    raise AssertionError(f"peer disconnected while waiting for {fields}")
                if all(frame.get(key) == value for key, value in fields.items()):
                    return frame
                seen.append(frame.get("type"))
        except TimeoutError:
            pass
        raise AssertionError(f"missing {fields}; received frame types {seen}")

    def register(self, username):
        self.send("register", username=username, password="course-demo-1234")
        assert self.expect(type="register_success", username=username)["session_ready"]

    def group(self, action, name, **fields):
        self.send("group_command", action=action, name=name, **fields)
        reply = self.expect(type="group_result", action=action, name=name)
        assert "error" not in reply, reply
        return reply


def model_fixture():
    requests = queue.Queue()

    class Handler(BaseHTTPRequestHandler):
        def do_POST(self):
            assert self.path == "/v1/chat/completions"
            request = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
            prompt = json.loads(request["messages"][-1]["content"])
            requests.put((request["model"], prompt))
            if "待办" in prompt["task"]:
                self.send_error(503)
                return
            reply = json.dumps({"choices": [{"message": {"content": "模型接口测试回复"}}]}).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(reply)))
            self.end_headers()
            self.wfile.write(reply)

        def log_message(self, *args):
            pass

    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    return server, requests


def exercise(http, tcp, requests, directory):
    def native(stack):
        return Peer(stack.enter_context(socket.create_connection(("127.0.0.1", tcp), timeout=4)))

    with ExitStack() as stack:
        alice, bob, carol = (native(stack) for _ in range(3))
        browser = Peer(stack.enter_context(connect(f"ws://127.0.0.1:{http}/ws")), native=False)
        login = encode_frame({"type": "register", "username": "alice", "password": "course-demo-1234"})
        chinese_message = encode_frame({"type": "chat", "text": "拆分 UTF-8 消息"})
        alice.sock.sendall(login[:2])
        time.sleep(0.03)
        alice.sock.sendall(login[2:9])
        time.sleep(0.03)
        alice.sock.sendall(login[9:] + chinese_message[:5])
        alice.sock.sendall(chinese_message[5:])
        assert alice.expect(type="register_success", username="alice")["session_ready"]
        alice.expect(type="chat", text="拆分 UTF-8 消息")
        bob.register("bob")
        carol.register("carol")
        browser.send("login", nickname="browser")
        browser.expect(type="login_success", nickname="browser")
        bob.send("online_users")
        assert set(bob.expect(type="online_users")["users"]) == {"alice", "bob", "carol", "browser"}

        bob.sock.sendall(encode_frame({"type": "chat", "text": "合帧甲"}) +
                         encode_frame({"type": "chat", "text": "合帧乙"}))
        for peer in (alice, bob, carol, browser):
            peer.expect(type="chat", text="合帧甲")
            peer.expect(type="chat", text="合帧乙")
        browser.send("chat", text="来自网页")
        alice.expect(type="chat", text="来自网页", **{"from": "browser"})
        print("PASS: three TCP clients, WebSocket interop, split/coalesced frames and online list")

        with socket.create_connection(("127.0.0.1", tcp), timeout=4) as invalid:
            invalid.sendall(struct.pack("!I", MAX_REQUEST + 1))
            assert invalid.recv(1) == b""
        with socket.create_connection(("127.0.0.1", tcp), timeout=4) as invalid:
            invalid.sendall(struct.pack("!I", 1) + b"{")
            assert read_frame(invalid)["type"] == "error"
            invalid.sendall(encode_frame({"type": "login", "nickname": "retry"}))
            assert read_frame(invalid)["type"] == "login_success"
        print("PASS: oversized length closes the connection; malformed JSON is recoverable")

        alice.send("dm", to="bob", text="private-only")
        bob.expect(type="dm", text="private-only")
        alice.group("create", "course")
        bob.group("apply", "course", reason="同组成员")
        alice.group("approve", "course", target="bob")
        carol.group("create", "other")
        carol.send("group_chat", group="other", text="other-room-only")
        carol.expect(type="group_chat", group="other")
        carol.send("group_chat", group="course", text="@Agent 总结")
        carol.expect(type="error", msg="请先加入群 course")

        alice.send("group_chat", group="course", text="待办：小王负责周五前提交测试报告")
        bob.expect(type="group_chat", group="course", **{"from": "alice"})
        bob.send("group_chat", group="course", text="recalled-only", msg_id="recall-demo")
        alice.expect(type="group_chat", msg_id="recall-demo")
        bob.send("recall", msg_id="recall-demo")
        alice.expect(type="recall", msg_id="recall-demo")
        bob.send("group_chat", group="course", text="@Agent 谁负责测试报告？")
        audit = alice.expect(type="group_chat", group="course", agent=True)
        assert audit["agent_tool"] == {"name": "read_chat_history", "status": "ok", "count": 1,
                                       "scope": "course", "requested_by": "bob"}, audit
        reply = alice.expect(type="group_chat", group="course", text="模型接口测试回复")
        assert reply["agent_request_id"] == audit["agent_request_id"]
        bob.expect(type="group_chat", msg_id=audit["msg_id"])
        bob.expect(type="group_chat", msg_id=reply["msg_id"])
        model, prompt = requests.get(timeout=4)
        assert model == "test-model"
        assert [row["text"] for row in prompt["history"]] == ["待办：小王负责周五前提交测试报告"]

        time.sleep(1.05)  # Bob has used the current one-second message quota.
        bob.send("group_chat", group="course", text="@Agent 提取待办")
        fallback_audit = alice.expect(type="group_chat", group="course", agent=True)
        fallback = alice.expect(type="group_chat", group="course", agent=True)
        assert fallback["agent_request_id"] == fallback_audit["agent_request_id"]
        assert "本地规则提取" in fallback["text"] and "小王负责" in fallback["text"]
        requests.get(timeout=4)
        print("PASS: private/group chat, authorized history, audit and model reply, model failure fallback")

        # A close with zero linger sends RST to the server.
        linger = struct.pack("HH" if os.name == "nt" else "ii", 1, 0)
        carol.sock.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, linger)
        carol.sock.close()
        browser.expect(type="system", msg="carol 离线了")
        alice.send("online_users")
        assert set(alice.expect(type="online_users")["users"]) == {"alice", "bob", "browser"}
        alice.send("chat", text="断线后仍可聊天")
        browser.expect(type="chat", text="断线后仍可聊天")
        with socket.create_connection(("127.0.0.1", tcp), timeout=4) as reconnected:
            peer = Peer(reconnected)
            peer.send("login", nickname="carol", password="course-demo-1234")
            peer.expect(type="login_success", nickname="carol")
        with closing(sqlite3.connect(directory / "data" / "chatroom.db")) as db:
            rows = db.execute("SELECT raw_json FROM messages WHERE json_extract(raw_json, '$.agent') = 1")
            recorded = [json.loads(row[0]) for row in rows]
        assert len(recorded) == 4 and all(row["group"] == "course" for row in recorded)
        assert requests.empty(), "unauthorized invocation reached the model"
        print("PASS: RST cleanup, re-login, persistent group-only audit and replies")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    default = "chatroom_server_v2.exe" if os.name == "nt" else "chatroom_server_v2"
    parser.add_argument("--server", type=Path, default=ROOT / "build" / default)
    args = parser.parse_args()
    fixture, requests = model_fixture()
    worker = threading.Thread(target=fixture.serve_forever)
    worker.start()
    try:
        with tempfile.TemporaryDirectory(prefix="chatroom-course-") as tmp:
            directory = Path(tmp)
            http, tcp = free_port(), free_port()
            while http == tcp:
                tcp = free_port()
            env = {key: value for key, value in os.environ.items()
                   if not key.startswith(("CHATROOM_", "DEEPSEEK_"))}
            env.update(CHATROOM_AGENT_ENDPOINT=f"http://127.0.0.1:{fixture.server_port}/v1/chat/completions",
                       CHATROOM_AGENT_MODEL="test-model", NO_PROXY="127.0.0.1")
            log = directory / "server.log"
            with log.open("wb") as output:
                server = subprocess.Popen([str(args.server.resolve()), "--port", str(http),
                                           "--tcp-port", str(tcp)], cwd=directory, env=env,
                                          stdout=output, stderr=subprocess.STDOUT)
            try:
                wait_for_http(server, http)
                exercise(http, tcp, requests, directory)
            except Exception:
                print(log.read_text(encoding="utf-8", errors="replace"), file=sys.stderr)
                raise
            finally:
                if server.poll() is None:
                    server.terminate()
                server.wait(timeout=6)
    finally:
        fixture.shutdown()
        worker.join()
        fixture.server_close()
    print("Course acceptance passed")


if __name__ == "__main__":
    main()
