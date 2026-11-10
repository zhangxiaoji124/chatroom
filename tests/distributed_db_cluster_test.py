#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
分布式数据库与分布式服务器端到端集成验证套件
(Distributed Database & Server E2E Verification Suite)

测试范围：
1. 分布式数据库跨节点账号增量复制 (Account Replication via Mesh Broadcast)
   - 节点 8081 注册账号 -> 节点 8082 即时从本地副本库鉴权成功
2. 分布式数据库凭据重置与一致性同步 (Password Reset Sync)
   - 节点 8081 凭 Recovery Key 重置密码 -> 节点 8082 旧密码失效，新密码鉴权成功
3. 分布式数据库断网节点追赶复制 (Catch-Up Replication for Reconnected Nodes)
   - 节点 8083 下线 -> 节点 8081 创建新账号并广播聊天 -> 节点 8083 重新拉起自动追赶历史数据
4. 分布式服务器全网在线状态同步 (Global Mesh Presence Tracking)
   - 跨节点在线/离线广播 -> 各节点 /api/users 与 WS 推送全局统一状态
5. 分布式网关最小活跃连接数负载均衡 (Least-Connections Dynamic Load Balancing)
   - 多客户端通过网关 8000 接入，网关按 active_conns 动态均衡流量
6. 分布式网关故障熔断与平滑转移 (Circuit-Breaker & Failover)
   - 单节点异常退出，网关熔断隔离故障节点，流量无缝分流至健康节点
"""

import os
import sys
import time
import json
import base64
import struct
import socket
import subprocess
import urllib.request
import urllib.error

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SERVER_BIN = os.path.join(ROOT, "build", "chatroom_server_v2.exe")
GATEWAY_PY = os.path.join(ROOT, "scripts", "gateway.py")

failures = 0

def check(condition: bool, msg: str):
    global failures
    if condition:
        print(f"  [PASS] {msg}")
    else:
        print(f"  [FAIL] {msg}")
        failures += 1

def wait_for_port(port: int, timeout: float = 12.0) -> bool:
    t0 = time.time()
    while time.time() - t0 < timeout:
        try:
            s = socket.create_connection(("127.0.0.1", port), timeout=0.5)
            s.close()
            return True
        except OSError:
            time.sleep(0.15)
    return False

def http_get(url: str, timeout: float = 4.0):
    req = urllib.request.Request(url, headers={"User-Agent": "DistTest/1.0"})
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return json.loads(resp.read().decode("utf-8"))

def http_post(url: str, data: dict, headers: dict = None, timeout: float = 4.0):
    body = json.dumps(data).encode("utf-8")
    req_headers = {"Content-Type": "application/json", "User-Agent": "DistTest/1.0"}
    if headers:
        req_headers.update(headers)
    req = urllib.request.Request(url, data=body, headers=req_headers, method="POST")
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return json.loads(resp.read().decode("utf-8"))

class SimpleWebSocket:
    """零外部依赖的原生 WebSocket 客户端"""
    def __init__(self, port: int, path: str = "/ws", timeout: float = 5.0):
        self.port = port
        self.socket = socket.create_connection(("127.0.0.1", port), timeout=timeout)
        self.socket.settimeout(timeout)
        key = base64.b64encode(os.urandom(16)).decode("ascii")
        request = (
            f"GET {path} HTTP/1.1\r\n"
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
                raise RuntimeError("WebSocket 连接在握手期间被关闭")
            response += chunk
        if b"101 Switching Protocols" not in response:
            raise RuntimeError(f"WebSocket 握手失败: {response!r}")

    def settimeout(self, timeout: float):
        self.socket.settimeout(timeout)

    def _read_exact(self, length: int) -> bytes:
        data = b""
        while len(data) < length:
            chunk = self.socket.recv(length - len(data))
            if not chunk:
                raise ConnectionError("WebSocket 连接已断开")
            data += chunk
        return data

    def send(self, text: str):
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

    def recv(self, timeout: float = 4.0) -> str:
        self.socket.settimeout(timeout)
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
            raise ConnectionError("WebSocket 对端发起关闭连接")
        return payload.decode("utf-8")

    def recv_json(self, timeout: float = 4.0):
        raw = self.recv(timeout=timeout)
        return json.loads(raw)

    def recv_until(self, predicate, timeout: float = 5.0):
        t0 = time.time()
        while time.time() - t0 < timeout:
            try:
                frame = self.recv_json(timeout=1.0)
                if predicate(frame):
                    return frame
            except Exception:
                pass
        return None

    def close(self):
        try:
            mask = os.urandom(4)
            self.socket.sendall(bytearray([0x88, 0x80]) + mask)
        except Exception:
            pass
        try:
            self.socket.close()
        except OSError:
            pass

def main():
    global failures
    print("=" * 70)
    print("  🚀 分布式数据库更新与分布式服务器成熟度集成测试")
    print("=" * 70)

    if not os.path.exists(SERVER_BIN):
        print(f"[FAIL] 找不到服务端可执行文件: {SERVER_BIN}")
        return 1

    procs = []

    # 启动 3 个 C++ 分布式节点和一个 Python 网关
    # 拓扑：全互联 Mesh (8081 <-> 8082 <-> 8083)
    p1 = subprocess.Popen(
        [SERVER_BIN, "8081", "--node-id", "dist_node_1", "--peers", "127.0.0.1:8082,127.0.0.1:8083"],
        cwd=ROOT, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
    )
    procs.append(("Node1", p1, 8081))

    p2 = subprocess.Popen(
        [SERVER_BIN, "8082", "--node-id", "dist_node_2", "--peers", "127.0.0.1:8081,127.0.0.1:8083"],
        cwd=ROOT, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
    )
    procs.append(("Node2", p2, 8082))

    p3 = subprocess.Popen(
        [SERVER_BIN, "8083", "--node-id", "dist_node_3", "--peers", "127.0.0.1:8081,127.0.0.1:8082"],
        cwd=ROOT, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
    )
    procs.append(("Node3", p3, 8083))

    p_gw = subprocess.Popen(
        [sys.executable, GATEWAY_PY, "--port", "8000", "--backends", "127.0.0.1:8081,127.0.0.1:8082,127.0.0.1:8083"],
        cwd=ROOT, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
    )
    procs.append(("Gateway", p_gw, 8000))

    try:
        print("\n[阶段 0] 等待 3 节点与网关端口初始化就绪...")
        check(wait_for_port(8081), "Node 1 (8081) 启动成功")
        check(wait_for_port(8082), "Node 2 (8082) 启动成功")
        check(wait_for_port(8083), "Node 3 (8083) 启动成功")
        check(wait_for_port(8000), "Gateway (8000) 启动成功")

        # 等待集群节点相互自发现与首次心跳完成
        time.sleep(3.0)

        # 验证集群自发现状态
        n1_nodes = http_get("http://127.0.0.1:8081/api/cluster/nodes")
        check(n1_nodes.get("clustered") is True and len(n1_nodes.get("nodes", [])) == 3,
              "Node 1 识别三节点全互连集群拓扑")

        gw_status = http_get("http://127.0.0.1:8000/api/gateway/status")
        healthy_backends = sum(1 for n in gw_status.get("nodes", []) if n.get("alive"))
        check(healthy_backends == 3, f"网关健康检查成功识别 3 个在线后端 (健康数: {healthy_backends})")

        # =====================================================================
        # 模块 1: 分布式数据库跨节点账号增量复制 (Account Replication)
        # =====================================================================
        print("\n" + "=" * 50)
        print("  【特性 1】分布式数据库：跨节点账号即时增量复制")
        print("=" * 50)

        test_user = f"SyncUser_{int(time.time()*1000)}"
        test_pass = "P@ssword_Initial_123"

        # 在 Node 1 (8081) 注册新账号
        ws1 = SimpleWebSocket(8081)
        ws1.send(json.dumps({
            "type": "register",
            "username": test_user,
            "password": test_pass
        }))
        reg_resp = ws1.recv_until(lambda f: f.get("type") in ("register_success", "error"))
        check(reg_resp is not None and reg_resp.get("type") == "register_success" and reg_resp.get("username") == test_user,
              f"Node 1 注册用户 {test_user} 成功")
        rec_key = reg_resp.get("recovery_key") if reg_resp else ""
        check(bool(rec_key and rec_key.startswith("REC-")), f"Node 1 成功返回密保恢复码: {rec_key}")
        ws1.close()

        # 等待节点间事件广播到达 Node 2 与 Node 3 并持久化至各自的 SQLite
        time.sleep(1.0)

        # 在从未直接注册该账号的 Node 2 (8082) 进行密码认证登录
        ws2 = SimpleWebSocket(8082)
        ws2.send(json.dumps({
            "type": "login",
            "nickname": test_user,
            "password": test_pass
        }))
        login2_resp = ws2.recv_until(lambda f: f.get("type") in ("login_success", "error"))
        check(login2_resp is not None and login2_resp.get("type") == "login_success",
              f"Node 2 成功利用本地复制副本对 {test_user} 鉴权通过并完成登录")
        ws2.close()

        # 在 Node 3 (8083) 验证账号复制存在性
        n3_users = http_get("http://127.0.0.1:8083/api/users")
        found_in_n3 = any(u.get("username") == test_user for u in n3_users)
        check(found_in_n3, f"Node 3 本地副本数据库成功同步存在账号 {test_user}")

        # =====================================================================
        # 模块 2: 分布式数据库跨节点凭据重置与一致性同步 (Password Reset Sync)
        # =====================================================================
        print("\n" + "=" * 50)
        print("  【特性 2】分布式数据库：跨节点密码重置与安全状态一致性")
        print("=" * 50)

        new_pass = "P@ssword_Updated_888"
        # 针对 Node 1 调用密码重置接口
        reset_res = http_post("http://127.0.0.1:8081/api/auth/reset_password", {
            "username": test_user,
            "recovery_key": rec_key,
            "new_password": new_pass
        })
        check(reset_res.get("status") == "ok", f"Node 1 执行密保重置密码成功")

        # 等待事件向 Node 2 同步
        time.sleep(1.0)

        # 在 Node 2 尝试用【旧密码】登录 -> 必须被拒绝
        ws2_old = SimpleWebSocket(8082)
        ws2_old.send(json.dumps({
            "type": "login",
            "nickname": test_user,
            "password": test_pass
        }))
        fail_resp = ws2_old.recv_until(lambda f: f.get("type") in ("login_success", "error"))
        check(fail_resp is not None and fail_resp.get("type") == "error", "Node 2 旧密码认证被成功拒绝 (数据已被增量更新覆盖)")
        ws2_old.close()

        # 在 Node 2 尝试用【新密码】登录 -> 必须成功
        ws2_new = SimpleWebSocket(8082)
        ws2_new.send(json.dumps({
            "type": "login",
            "nickname": test_user,
            "password": new_pass
        }))
        success_resp = ws2_new.recv_until(lambda f: f.get("type") in ("login_success", "error"))
        check(success_resp is not None and success_resp.get("type") == "login_success", "Node 2 使用新密码认证登录成功 (分布式凭据一致)")
        ws2_new.close()

        # =====================================================================
        # 模块 3: 分布式数据库断网节点追赶复制 (Catch-Up Replication)
        # =====================================================================
        print("\n" + "=" * 50)
        print("  【特性 3】分布式数据库：断网节点重启追赶复制 (Catch-Up)")
        print("=" * 50)

        # 模拟 Node 3 掉线宕机
        print("  [仿真] 强制关闭 Node 3 (8083)...")
        p3.terminate()
        p3.wait(timeout=2.0)

        # 在 Node 3 离线期间，在 Node 1 注册新账号 OfflineUser
        offline_user = f"OfflineUser_{int(time.time()*1000)}"
        offline_pass = "Pass_Offline_999"
        ws1_off = SimpleWebSocket(8081)
        ws1_off.send(json.dumps({
            "type": "register",
            "username": offline_user,
            "password": offline_pass
        }))
        off_reg = ws1_off.recv_until(lambda f: f.get("type") in ("register_success", "error"))
        check(off_reg is not None and off_reg.get("type") == "register_success", f"Node 3 离线期间，Node 1 注册用户 {offline_user} 成功")
        ws1_off.close()

        # 重新启动 Node 3 (8083) 并指向 Node 1 和 Node 2
        print("  [仿真] 重启 Node 3 (8083) 并触发自动数据追赶 (catchup_from_peers)...")
        p3_restart = subprocess.Popen(
            [SERVER_BIN, "8083", "--node-id", "dist_node_3", "--peers", "127.0.0.1:8081,127.0.0.1:8082"],
            cwd=ROOT, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
        )
        procs[2] = ("Node3_Restarted", p3_restart, 8083)
        check(wait_for_port(8083), "Node 3 重新拉起成功")

        # 等待 Node 3 启动后的后台追赶线程执行 (启动 600ms 后触发)
        time.sleep(2.5)

        # 在重启后的 Node 3 直接使用 OfflineUser 登录验证追赶效果
        ws3_catchup = SimpleWebSocket(8083)
        ws3_catchup.send(json.dumps({
            "type": "login",
            "nickname": offline_user,
            "password": offline_pass
        }))
        catchup_login = ws3_catchup.recv_until(lambda f: f.get("type") in ("login_success", "error"))
        check(catchup_login is not None and catchup_login.get("type") == "login_success",
              f"Node 3 重启后通过 catchup_from_peers 自动补齐离线数据，成功鉴权 {offline_user}！")
        ws3_catchup.close()

        # =====================================================================
        # 模块 4: 分布式服务器全局在线状态感知与网格同步 (Global Presence)
        # =====================================================================
        print("\n" + "=" * 50)
        print("  【特性 4】分布式服务器：全集群跨节点用户在线感知 (Global Presence)")
        print("=" * 50)

        # 客户端 A 登录 Node 1
        ws_mesh_a = SimpleWebSocket(8081)
        ws_mesh_a.send(json.dumps({"type": "login", "nickname": "PresenceAlice"}))
        r_a = ws_mesh_a.recv_until(lambda f: f.get("type") in ("login_success", "error"))
        check(r_a is not None and r_a.get("type") == "login_success", "PresenceAlice 登录 Node 1 成功")

        # 客户端 B 登录 Node 2
        ws_mesh_b = SimpleWebSocket(8082)
        ws_mesh_b.send(json.dumps({"type": "login", "nickname": "PresenceBob"}))
        r_b = ws_mesh_b.recv_until(lambda f: f.get("type") in ("login_success", "error"))
        check(r_b is not None and r_b.get("type") == "login_success", "PresenceBob 登录 Node 2 成功")

        # 等待跨节点 Presence 事件广播稳定
        stats1 = {}
        stats2 = {}
        t0 = time.time()
        while time.time() - t0 < 5.0:
            stats1 = http_get("http://127.0.0.1:8081/api/stats")
            stats2 = http_get("http://127.0.0.1:8082/api/stats")
            if stats1.get("cluster_online_users", 0) >= 2 and stats2.get("cluster_online_users", 0) >= 2:
                break
            time.sleep(0.3)

        check(stats1.get("cluster_online_users", 0) >= 2,
              f"Node 1 全集群统计感知到 >=2 在线用户 (当前: {stats1.get('cluster_online_users')})")
        check(stats2.get("cluster_online_users", 0) >= 2,
              f"Node 2 全集群统计感知到 >=2 在线用户 (当前: {stats2.get('cluster_online_users')})")

        # PresenceAlice 退出
        ws_mesh_a.close()

        stats2_after = {}
        t1 = time.time()
        while time.time() - t1 < 5.0:
            stats2_after = http_get("http://127.0.0.1:8082/api/stats")
            if stats2_after.get("cluster_online_users", 0) < stats2.get("cluster_online_users", 0):
                break
            time.sleep(0.3)

        check(stats2_after.get("cluster_online_users", 0) < stats2.get("cluster_online_users", 0),
              f"Node 1 用户退出后，Node 2 集群感知计数动态下调 (最新: {stats2_after.get('cluster_online_users')})")
        ws_mesh_b.close()

        # =====================================================================
        # 模块 5: 分布式网关最小活跃连接数负载均衡 (Least-Connections LB)
        # =====================================================================
        print("\n" + "=" * 50)
        print("  【特性 5】分布式网关：最小连接数动态负载均衡 (Least-Connections)")
        print("=" * 50)

        # 通过网关 8000 发起 3 个并发 WebSocket 握手
        gw_conns = []
        try:
            for i in range(3):
                c = SimpleWebSocket(8000)
                gw_conns.append(c)

            gw_status_conns = http_get("http://127.0.0.1:8000/api/gateway/status")
            active_sum = sum(n.get("active_conns", 0) for n in gw_status_conns.get("nodes", []))
            check(active_sum == 3, f"网关精准追踪 3 个活跃 WebSocket 双工代理通道 (当前活跃: {active_sum})")

            # 验证各节点是否被打散（Least-Connections 策略下，3 个连接应均衡分配给不同节点）
            busy_nodes = sum(1 for n in gw_status_conns.get("nodes", []) if n.get("active_conns", 0) > 0)
            check(busy_nodes >= 2, f"连接被动态分散到多个后端节点 (负载节点数: {busy_nodes}/3)")
        finally:
            for c in gw_conns:
                c.close()

        # =====================================================================
        # 模块 6: 分布式网关故障熔断与故障转移 (Circuit Breaker & Failover)
        # =====================================================================
        print("\n" + "=" * 50)
        print("  【特性 6】分布式网关：故障自动熔断隔离与无缝平滑转移")
        print("=" * 50)

        # 仿真杀死 Node 1 (8081)
        print("  [仿真] 故障注入：切断 Node 1 (8081)...")
        p1.terminate()
        p1.wait(timeout=2.0)

        # 等待网关健康检查探测到失败并触发熔断 (每 2 秒检测，>=2 次失败熔断)
        print("  [等待] 等待网关熔断器进入 OPEN 状态...")
        circuit_open = False
        for _ in range(30):
            time.sleep(1.0)
            gw_check = http_get("http://127.0.0.1:8000/api/gateway/status")
            n1_info = next((n for n in gw_check.get("nodes", []) if n.get("port") == 8081), None)
            if n1_info and not n1_info.get("alive"):
                circuit_open = True
                break

        check(circuit_open, "网关熔断机制已生效：故障节点 8081 被标记为隔离/非健康")

        # 此时客户端继续通过网关 8000 发送请求或登录，网关应平滑转移至 8082/8083，绝不抛出 502
        ws_failover = SimpleWebSocket(8000)
        ws_failover.send(json.dumps({"type": "login", "nickname": "SurvivorUser"}))
        survivor_resp = ws_failover.recv_until(lambda f: f.get("type") in ("login_success", "error"))
        check(survivor_resp is not None and survivor_resp.get("type") == "login_success",
              f"在 8081 故障隔离期间，网关透明故障转移 (成功在端口 {survivor_resp.get('port') if survivor_resp else 'unknown'} 完成业务登录)！")
        ws_failover.close()

    finally:
        print("\n[清理] 正在终止所有测试子进程...")
        for name, p, port in procs:
            try:
                p.terminate()
                p.wait(timeout=1.5)
            except Exception:
                try: p.kill()
                except Exception: pass

    print("\n" + "=" * 70)
    if failures == 0:
        print("  🎉 全部 6 大分布式核心模块与成熟度指标端到端验证通过 (0 failures)！")
        print("=" * 70)
        return 0
    else:
        print(f"  ❌ 验证未完全通过：共有 {failures} 项断言失败")
        print("=" * 70)
        return 1

if __name__ == "__main__":
    sys.exit(main())
