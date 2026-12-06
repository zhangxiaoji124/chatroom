# 计算机网络课程设计：TCP 接口与 Agent

## TCP Socket 接口模块

系统采用客户端–服务器结构。原生客户端通过 IPv4 TCP 连接 C++ 服务端，服务端完成连接接收、应用层拆帧、用户身份识别、消息路由和断线清理。TCP 与浏览器 WebSocket 使用各自的传输入口，并调用同一个 `ChatServer::handle_session`。同一服务实例中的两个入口共享在线用户、群成员权限和 SQLite 消息数据。

| 模块 | 入口 | 职责 |
| --- | --- | --- |
| TCP 连接与编解码 | [tcp_server.cpp](../src/tcp_server.cpp) | `socket → bind → listen → accept`，按长度读取和写入完整帧 |
| 业务会话 | [server.cpp](../src/server.cpp) | JSON 校验、注册和登录、用户列表、私聊、广播、群组与 Agent |
| 在线消息分发 | [ws_handler.cpp](../src/ws_handler.cpp) | 维护昵称到发送回调的映射，按昵称或群成员投递 |
| 原生客户端 | [tcp_client.py](../scripts/tcp_client.py) | 连接服务端，接收并展示实时消息，提供交互命令 |

### 帧格式

连接建立后即可发请求。字节流使用统一的应用层帧结构，客户端请求、服务端响应和异步推送都采用这一格式。TCP 握手、排序、丢包重传和流量控制由操作系统处理。

| 字节范围 | 字段 | 规则 |
| --- | --- | --- |
| 0–3 | `length` | 无符号 32 位整数，网络字节序。表示负载长度，单位为字节 |
| 4 至 `3 + length` | `payload` | 一个 UTF-8 JSON 对象，必须有字符串字段 `type` |

例如 `{"type":"online_users"}` 编码后为 23 字节，长度头为 `00 00 00 17`，后面紧跟 JSON 负载。下一帧紧接当前负载的末字节。接收方先循环读取 4 字节，再按长度循环读取负载。一次发送拆成多次读取时持续累积。一次收到多帧时按长度消费当前帧，其余字节留给下一轮读取。发送方同样循环处理短写，并用每条 TCP 连接的发送锁保持帧完整。

客户端请求上限 256 KiB，服务端帧上限 8 MiB。长度非法、收到 EOF 或半帧超过 15 秒时结束连接并清理会话。完整帧中的 JSON 或消息格式错误由 `error` 响应提示，客户端可以继续发送。一个 TCP 监听器最多维护 64 条连接。原生 TCP 默认关闭，启用后默认绑定 `127.0.0.1`。实验机之间演示可用 `--tcp-host` 绑定目标网卡的 IPv4 地址。原生连接会明文传输账号与消息，跨机器演示请在受信实验网中使用测试账号。

### 常用请求

| `type` | 客户端字段 | 响应或推送 |
| --- | --- | --- |
| `register` | `username`、`password` | `register_success`，`session_ready` 表示是否已建立会话 |
| `login` | `nickname`、`password`（访客留空） | `login_success` 或 `error` |
| `online_users` | 无 | `online_users`，其中 `users` 是昵称数组 |
| `chat` | `text`，可选 `msg_id` | 向发送方发 `ack`，向大厅广播 `chat` |
| `dm` | `to`、`text`，可选 `msg_id` | `ack` 和定向 `dm` |
| `group_command` | `action`、`name`，按需加 `target`、`reason` | `group_result` |
| `group_chat` | `group`、`text`，可选 `msg_id` | `ack`，向授权群成员投递 `group_chat` |

在线列表和聊天操作要求已登录，群组要求注册账号。服务端从当前连接确定发送者。收到 `ack` 表示服务端处理了消息，接收方状态由业务层单独维护。连接关闭时注销发送回调、释放在线状态并广播离线事件。

## 会话 Agent 与工具调用

用户在群内发送 `@Agent 总结`、`@Agent 提取待办` 或 `@Agent 谁负责测试报告？`，服务端先按普通群消息鉴权和投递，再把 Agent 请求交给后台线程。公共大厅也可用 `@Agent` 获取大厅的会话历史。

1. `read_chat_history` 调用 [StorageManager::agent_history](../src/storage.cpp)，在数据库锁内检查发起人的群成员资格并执行 SQLite 查询。
2. Agent 从最近的候选记录中选取至多 30 条当前会话的文本，每条最多读取 500 个字符。查询排除私聊、其他会话、撤回内容和本 Agent 产生的记录，分析前过滤以 Agent 呼叫开头的消息。
3. 服务端把工具名、状态、会话、请求者和条数写入群内工具记录，后台日志也会输出调用。记录与回复通过 `agent_request_id` 关联并持久化。
4. Agent 使用有权限的记录生成回复。模型不可用时，摘要走本地摘录，待办走本地关键词提取，问答提示需要模型。后台请求不阻塞聊天收发。

管理员可设置 `CHATROOM_AGENT_ENDPOINT`（完整的 OpenAI 兼容聊天补全地址）和 `CHATROOM_AGENT_MODEL`（本机已可用的模型名）。对于支持推理强度参数的端点，可用 `CHATROOM_AGENT_REASONING_EFFORT` 设置兼容的取值。使用现有 DeepSeek 配置处理会话记录时，设置 `CHATROOM_AGENT_ALLOW_CLOUD_HISTORY=1`，服务端才会把该范围的聊天文本发给 DeepSeek。演示时可以直接使用本地摘录与待办提取，或接入真实模型展示会话问答。

若已安装 Ollama 并有 `qwen3:8b` 模型，在一个终端运行 `ollama serve`，在启动聊天室的 PowerShell 终端设置下列环境变量。`none` 用于降低这个会话模型的延迟。 [Ollama 兼容接口说明](https://docs.ollama.com/api/openai-compatibility)

```powershell
$env:CHATROOM_AGENT_ENDPOINT = 'http://127.0.0.1:11434/v1/chat/completions'
$env:CHATROOM_AGENT_MODEL = 'qwen3:8b'
$env:CHATROOM_AGENT_REASONING_EFFORT = 'none'
.\build\chatroom_server_v2.exe --port 18080 --tcp-port 18090
```

## 运行与验收

在仓库根目录使用 GCC/MinGW、C++20 和 Python 3.8+。模型请求依赖系统 `curl`。Windows 构建与运行命令如下。

```powershell
mingw32-make -j4 server
.\build\chatroom_server_v2.exe --port 18080 --tcp-port 18090
python scripts/tcp_client.py --host 127.0.0.1 --port 18090
```

Ubuntu/WSL 可使用 `make -j4 server` 和 `./build/chatroom_server_v2 --port 18080 --tcp-port 18090`。网页入口为 `http://127.0.0.1:18080/`。同一账号在同一时刻使用一个会话。若已有 Windows 进程占用默认二进制，可用 `mingw32-make -j4 server TARGET=build/chatroom_course.exe` 生成独立版本。并行开第二个实例时使用独立的运行目录和空闲端口。若需要网页入口，可将项目的 `web` 目录复制到独立运行目录。Windows 端口报错 10013 时可用 `netsh interface ipv4 show excludedportrange protocol=tcp` 查看保留范围，再选一个可用端口。

| 课程要求 | 实现与验证 |
| --- | --- |
| TCP、多端在线、粘包、半包 | 新增原生 TCP 接口。三个原生客户端与一个 WebSocket 客户端同场在线，分次发送帧头和负载、一次发送两帧均正常 |
| 注册登录、在线列表、私聊、群聊、可操作客户端 | 注册登录、列表和私聊群聊已联调。网页和终端均可使用 |
| 异常断线 | TCP 客户端发送 RST 后，其余客户端收到离线提示、在线列表更新，断开账号可重新登录 |
| Agent 与真实工具 | 群内呼叫触发真实 SQLite 查询，发送群内工具记录和回复。测试验证了私聊、其他群及撤回内容未出现在模型请求中 |
| 问答、摘要、待办与无模型降级 | 用本机 Ollama 的 Qwen3 8B 完成问答、摘要与待办提取。另用本地测试 HTTP 服务返回 503，验证待办降级和聊天继续收发 |
| 至少两项自定义功能 | 历史持久化与关键词检索、消息撤回。单元测试覆盖检索和撤回，集成测试检查撤回后的记录隔离与 Agent 输出持久化 |

```powershell
mingw32-make -j4 test
python -m pip install websockets
python -X utf8 tests/course_e2e.py --server build/chatroom_server_v2.exe
```

验收脚本使用独立的临时数据目录、三个原生 Socket、一个 WebSocket 以及本机测试模型服务。模型接口返回值由测试服务提供。服务端正常执行数据库工具，测试读取模型请求中的实际记录并检查返回与降级行为。

Windows 和 WSL Ubuntu 的单元测试与课程端到端验收均通过。WSL 另通过集群节点离线后恢复时的消息撤回同步测试。真实模型联调使用独立的测试群，工具读取到 1 条已授权的任务消息。Qwen3 回答小王负责网络连通性测试，摘要和待办分别标出小王的截止时间为周五前、小李的截止时间未明确。

### 课堂演示与截图顺序

打开三个终端，用 `/register alice`、`/register bob`、`/register carol` 注册测试账号。Alice 执行 `/users` 后发送 `/dm bob 私聊演示`，检查只有对应会话收到私聊。Alice 用 `/create 课程组` 建群，Bob 和 Carol 用 `/apply 课程组 同组验收` 申请，再由 Alice 分别批准。

先发 `/group 课程组 待办：小王负责周五前提交测试报告`，再发 `/group 课程组 @Agent 提取待办`。截图应显示三端在线、授权工具记录和随后出现的待办结果。强制结束一个客户端，再截图记录离线通知和其余客户端继续聊天。若课堂要求展示模型问答，提前启动并配置真实模型，再在群中询问负责人。组员分工、课堂 PPT、运行录屏和个人心得由实际演示和提交材料填写。
