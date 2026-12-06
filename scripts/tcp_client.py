"""Interactive client for Chatroom's length-prefixed TCP interface."""

import argparse
import getpass
import json
import shlex
import socket
import struct
import threading


MAX_REQUEST = 256 * 1024
MAX_RESPONSE = 8 * 1024 * 1024


def encode_frame(message):
    payload = json.dumps(message, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
    if not 0 < len(payload) <= MAX_REQUEST:
        raise ValueError("消息超过 TCP 单帧大小限制")
    return struct.pack("!I", len(payload)) + payload


def read_exact(sock, size):
    data = bytearray()
    while len(data) < size:
        received = sock.recv(size - len(data))
        if not received:
            if not data:
                return None
            raise EOFError("连接在帧中途关闭")
        data.extend(received)
    return data


def read_frame(sock):
    header = read_exact(sock, 4)
    if header is None:
        return None
    (size,) = struct.unpack("!I", header)
    if not 0 < size <= MAX_RESPONSE:
        raise ValueError("服务端帧长度无效")
    payload = read_exact(sock, size)
    if payload is None:
        raise EOFError("连接在帧中途关闭")
    frame = json.loads(payload.decode("utf-8"))
    if not isinstance(frame, dict):
        raise ValueError("服务端消息应为 JSON 对象")
    return frame


HELP = """命令
  /register USER              注册并登录
  /login USER                 登录，访客可留空密码
  /users                      查看在线用户
  /dm USER TEXT               私聊
  /groups                     查看群组
  /create GROUP               创建群组
  /apply GROUP REASON         申请入群
  /approve GROUP USER         群主批准入群
  /group GROUP TEXT           发群消息
  /history GROUP              查询群历史
  /help  /quit
直接输入文字发送至公共大厅。群名含空格时请加双引号。
在群消息中输入 @Agent 总结 或 @Agent 提取待办。"""


def command(line):
    if not line.startswith("/"):
        return {"type": "chat", "text": line}
    name, *args = shlex.split(line)
    if name in {"/register", "/login"} and len(args) == 1:
        password = getpass.getpass("密码：")
        if name == "/register":
            return {"type": "register", "username": args[0], "password": password}
        return {"type": "login", "nickname": args[0], "password": password}
    if name == "/users" and not args:
        return {"type": "online_users"}
    if len(args) >= 2 and name in {"/dm", "/group"}:
        field = "to" if name == "/dm" else "group"
        kind = "dm" if name == "/dm" else "group_chat"
        return {"type": kind, field: args[0], "text": " ".join(args[1:])}
    if name == "/groups" and not args:
        return {"type": "group_command", "action": "list"}
    if name in {"/create", "/history"} and len(args) == 1:
        return {"type": "group_command", "action": name[1:], "name": args[0]}
    if name == "/apply" and len(args) >= 2:
        return {"type": "group_command", "action": "apply", "name": args[0],
                "reason": " ".join(args[1:])}
    if name == "/approve" and len(args) == 2:
        return {"type": "group_command", "action": "approve", "name": args[0],
                "target": args[1]}
    raise ValueError("命令或参数无效，输入 /help 查看用法")


def display(frame):
    kind = frame.get("type")
    if kind in {"chat", "group_chat", "dm"}:
        channel = frame.get("group") or ("私聊 → " + frame["to"] if kind == "dm" else "大厅")
        print(f"\n[{channel}] {frame['from']}：{frame['text']}", flush=True)
    elif kind in {"register_success", "login_success", "system", "error"}:
        print(f"\n[{kind}] {frame.get('msg') or frame.get('nickname', '')}", flush=True)
        if frame.get("recovery_key"):
            print(f"请保存本账号的恢复码：{frame['recovery_key']}", flush=True)
    elif kind == "online_users":
        print("\n在线用户：" + "、".join(frame["users"]), flush=True)
    elif kind in {"group_result", "dm_history", "unread_sync"}:
        print("\n" + json.dumps(frame, ensure_ascii=False, indent=2), flush=True)


def receive(sock, disconnected):
    try:
        while (message := read_frame(sock)) is not None:
            display(message)
    except (EOFError, OSError, ValueError) as error:
        if not disconnected.is_set():
            print(f"\n读取失败：{error}", flush=True)
    finally:
        if not disconnected.is_set():
            print("\n连接已关闭，按 Enter 退出。", flush=True)
        disconnected.set()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=18090)
    args = parser.parse_args()
    try:
        with socket.create_connection((args.host, args.port), timeout=5) as sock:
            sock.settimeout(None)
            print(f"已连接 {args.host}:{args.port}，输入 /help 查看命令。")
            disconnected = threading.Event()
            reader = threading.Thread(target=receive, args=(sock, disconnected))
            reader.start()
            try:
                while not disconnected.is_set():
                    line = input("> ").strip()
                    if line == "/quit" or disconnected.is_set():
                        break
                    if line == "/help":
                        print(HELP)
                    elif line:
                        try:
                            sock.sendall(encode_frame(command(line)))
                        except ValueError as error:
                            print(error)
            except (EOFError, KeyboardInterrupt):
                pass
            finally:
                disconnected.set()
                try:
                    sock.shutdown(socket.SHUT_RDWR)
                except OSError:
                    pass
                reader.join()
    except OSError as error:
        print(f"TCP 连接失败：{error}")
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
