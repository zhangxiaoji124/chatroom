using System;
using System.Collections;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using System.Web.Script.Serialization;
using System.Windows.Forms;

internal sealed class TcpChatConnection : IDisposable
{
    private const int MaxRequest = 256 * 1024;
    private const int MaxResponse = 8 * 1024 * 1024;
    private static readonly Encoding Utf8 = new UTF8Encoding(false, true);
    private readonly TcpClient socket;
    private readonly NetworkStream stream;
    private readonly JavaScriptSerializer reader = new JavaScriptSerializer { MaxJsonLength = MaxResponse };
    private readonly JavaScriptSerializer writer = new JavaScriptSerializer { MaxJsonLength = MaxRequest };
    private readonly object sendLock = new object();

    private TcpChatConnection(TcpClient socket)
    {
        this.socket = socket;
        stream = socket.GetStream();
    }

    internal static TcpChatConnection Connect(string host, int port, int timeout = 5000, int readTimeout = 0)
    {
        var socket = new TcpClient(AddressFamily.InterNetwork);
        try
        {
            var attempt = socket.BeginConnect(host, port, null, null);
            using (var complete = attempt.AsyncWaitHandle)
            {
                if (!complete.WaitOne(timeout))
                    throw new IOException("连接超时，请检查 IP、TCP 端口和对方防火墙。");
                socket.EndConnect(attempt);
            }
            socket.NoDelay = true;
            socket.SendTimeout = 5000;
            socket.ReceiveTimeout = readTimeout;
            return new TcpChatConnection(socket);
        }
        catch
        {
            socket.Close();
            throw;
        }
    }

    internal void Send(Dictionary<string, object> frame)
    {
        lock (sendLock)
        {
            var body = Utf8.GetBytes(writer.Serialize(frame));
            if (body.Length < 1 || body.Length > MaxRequest)
                throw new InvalidDataException("消息超过 TCP 单帧 256 KiB 限制。");
            byte[] header = BitConverter.GetBytes(IPAddress.HostToNetworkOrder(body.Length));
            stream.Write(header, 0, header.Length);
            stream.Write(body, 0, body.Length);
        }
    }

    private byte[] ReadExact(int length)
    {
        byte[] buffer = new byte[length];
        int offset = 0;
        while (offset < length)
        {
            int received = stream.Read(buffer, offset, length - offset);
            if (received == 0) throw new EndOfStreamException("主机已断开连接。");
            offset += received;
        }
        return buffer;
    }

    internal Dictionary<string, object> Read()
    {
        int length = IPAddress.NetworkToHostOrder(BitConverter.ToInt32(ReadExact(sizeof(int)), 0));
        if (length < 1 || length > MaxResponse)
            throw new InvalidDataException("主机返回了不符合 Chatroom 协议的消息长度。");
        return reader.Deserialize<Dictionary<string, object>>(Utf8.GetString(ReadExact(length)));
    }

    internal static Dictionary<string, object> Frame(string type, params string[] fields)
    {
        var frame = new Dictionary<string, object> { { "type", type } };
        for (int i = 0; i < fields.Length; i += 2)
            frame.Add(fields[i], fields[i + 1]);
        return frame;
    }

    public void Dispose() { socket.Close(); }
}

internal sealed class PortableTcpClient : Form
{
    private readonly string host;
    private readonly int port;
    private readonly TextBox username = new TextBox { Width = 130, MaxLength = 24 };
    private readonly TextBox password = new TextBox { Width = 140, MaxLength = 64, UseSystemPasswordChar = true };
    private readonly Button login = new Button { Text = "登录", AutoSize = true };
    private readonly Button register = new Button { Text = "注册", AutoSize = true };
    private readonly Button disconnect = new Button { Text = "断开", AutoSize = true, Enabled = false };
    private readonly Button refresh = new Button { Text = "刷新名单", AutoSize = true };
    private readonly ComboBox scope = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Width = 95 };
    private readonly ComboBox target = new ComboBox { Width = 160, MaxLength = 96 };
    private readonly TextBox message = new TextBox { Dock = DockStyle.Fill, MaxLength = 16000 };
    private readonly Button send = new Button { Text = "发送", Dock = DockStyle.Fill };
    private readonly RichTextBox transcript = new RichTextBox {
        Dock = DockStyle.Fill, ReadOnly = true, BackColor = Color.White, DetectUrls = false
    };
    private readonly Label status = new Label { Dock = DockStyle.Fill, TextAlign = ContentAlignment.MiddleLeft };
    private readonly List<string> online = new List<string>();
    private readonly List<string> groups = new List<string>();
    private TcpChatConnection connection;
    private string nickname = "";
    private bool busy;
    private bool groupAccount;
    private bool awaitingAuth;

    internal PortableTcpClient(string host, int port)
    {
        this.host = host;
        this.port = port;
        Text = "Chatroom · 原生 TCP · " + host + ":" + port;
        StartPosition = FormStartPosition.CenterParent;
        ClientSize = new Size(780, 540);
        MinimumSize = new Size(690, 440);
        Font = new Font("Microsoft YaHei UI", 9F);
        AutoScaleMode = AutoScaleMode.Dpi;
        status.Text = "输入账号并登录。游客可以留空密码。";

        var body = new TableLayoutPanel { Dock = DockStyle.Fill, Padding = new Padding(12), ColumnCount = 1, RowCount = 5 };
        body.RowStyles.Add(new RowStyle(SizeType.Absolute, 36));
        body.RowStyles.Add(new RowStyle(SizeType.Absolute, 30));
        body.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        body.RowStyles.Add(new RowStyle(SizeType.Absolute, 35));
        body.RowStyles.Add(new RowStyle(SizeType.Absolute, 34));
        var auth = new FlowLayoutPanel { Dock = DockStyle.Fill, WrapContents = false };
        auth.Controls.AddRange(new Control[] { Caption("账号"), username, Caption("密码"), password, login, register, disconnect });
        var channel = new FlowLayoutPanel { Dock = DockStyle.Fill, WrapContents = false };
        scope.Items.AddRange(new object[] { "全局", "私聊", "群聊" });
        scope.SelectedIndex = 0;
        var history = new Button { Text = "查看历史", AutoSize = true };
        var groupActions = new Button { Text = "群组命令", AutoSize = true };
        channel.Controls.AddRange(new Control[] { Caption("会话"), scope, target, refresh, history, groupActions });
        var composer = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 2, RowCount = 1 };
        composer.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        composer.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 80));
        composer.Controls.Add(message, 0, 0);
        composer.Controls.Add(send, 1, 0);
        body.Controls.Add(auth, 0, 0);
        body.Controls.Add(status, 0, 1);
        body.Controls.Add(transcript, 0, 2);
        body.Controls.Add(channel, 0, 3);
        body.Controls.Add(composer, 0, 4);
        Controls.Add(body);

        login.Click += async delegate { await Authenticate(false); };
        register.Click += async delegate { await Authenticate(true); };
        disconnect.Click += delegate { CloseConnection("已断开，可重新登录。"); };
        username.KeyDown += async (sender, e) =>
        {
            if (e.KeyCode != Keys.Enter || !login.Enabled) return;
            e.SuppressKeyPress = true;
            await Authenticate(false);
        };
        scope.SelectedIndexChanged += delegate { UpdateTargets(""); };
        refresh.Click += async delegate { await RefreshLists(); };
        history.Click += async delegate { await RequestHistory(); };
        groupActions.Click += delegate
        {
            Append("群组命令：/create 群名、/apply 群名、/approve 群名|用户名、/groups。"
                 + "加入群后选择「群聊」和群名，再发 @Agent 提取待办。");
        };
        send.Click += async delegate { await SendMessage(); };
        message.KeyDown += async (sender, e) =>
        {
            if (e.KeyCode != Keys.Enter) return;
            e.SuppressKeyPress = true;
            await SendMessage();
        };
        FormClosed += delegate { if (connection != null) connection.Dispose(); };
        UpdateButtons();
    }

    private static Label Caption(string text)
    {
        return new Label { Text = text, AutoSize = true, Margin = new Padding(2, 7, 2, 0) };
    }

    private void UpdateButtons()
    {
        login.Enabled = register.Enabled = nickname.Length == 0 && !busy && !awaitingAuth;
        disconnect.Enabled = connection != null && !busy;
        username.Enabled = password.Enabled = nickname.Length == 0 && !busy;
        message.Enabled = send.Enabled = refresh.Enabled = nickname.Length > 0 && !busy;
        target.Enabled = scope.SelectedIndex > 0 && nickname.Length > 0;
    }

    private void CloseConnection(string note)
    {
        var previous = connection;
        connection = null;
        nickname = "";
        groupAccount = false;
        awaitingAuth = false;
        if (previous != null) previous.Dispose();
        online.Clear();
        groups.Clear();
        UpdateTargets("");
        status.Text = note;
        UpdateButtons();
    }

    private async Task Authenticate(bool create)
    {
        if (busy || awaitingAuth || nickname.Length > 0) return;
        string name = username.Text.Trim();
        string secret = password.Text;
        if (name.Length == 0 || (create && secret.Length < 3))
        {
            status.Text = "请输入账号。注册密码至少需要 3 位。";
            return;
        }
        busy = true;
        UpdateButtons();
        try
        {
            if (connection == null)
            {
                status.Text = "正在连接 " + host + ":" + port + "…";
                var active = await Task.Run(() => TcpChatConnection.Connect(host, port));
                if (IsDisposed) { active.Dispose(); return; }
                connection = active;
                new Thread(() => Receive(active)) { IsBackground = true }.Start();
            }
            var frame = create
                ? TcpChatConnection.Frame("register", "username", name, "password", secret)
                : TcpChatConnection.Frame("login", "nickname", name, "password", secret);
            status.Text = "正在验证账号…";
            awaitingAuth = true;
            await Write(connection, frame);
            password.Clear();
        }
        catch (Exception ex) { CloseConnection(ex.Message); }
        finally { busy = false; if (!IsDisposed) UpdateButtons(); }
    }

    private void Receive(TcpChatConnection active)
    {
        try
        {
            while (true)
            {
                var frame = active.Read();
                Post(delegate { if (connection == active) HandleFrame(frame); });
            }
        }
        catch (Exception ex)
        {
            Post(delegate { if (connection == active) CloseConnection("连接已断开：" + ex.Message); });
        }
        finally { active.Dispose(); }
    }

    private void Post(Action action)
    {
        try { BeginInvoke(action); }
        catch (InvalidOperationException) { }
    }

    private static string Field(Dictionary<string, object> frame, string key)
    {
        object value;
        return frame.TryGetValue(key, out value) ? Convert.ToString(value) : "";
    }

    private static IEnumerable ArrayField(Dictionary<string, object> frame, string key)
    {
        object value;
        return frame.TryGetValue(key, out value) ? value as IList ?? new object[0] : new object[0];
    }

    private async void HandleFrame(Dictionary<string, object> frame)
    {
        string type = Field(frame, "type");
        switch (type)
        {
            case "register_success":
            case "login_success":
                awaitingAuth = false;
                if (type == "register_success" && Field(frame, "recovery_key").Length > 0)
                    MessageBox.Show(this, "请保存账号恢复码：" + Field(frame, "recovery_key"), "注册成功");
                nickname = type == "login_success" ? Field(frame, "nickname") : Field(frame, "username");
                if (type == "register_success" && Field(frame, "session_ready") != "True") nickname = "";
                groupAccount = Field(frame, "group_account") == "True";
                status.Text = nickname.Length == 0 ? Field(frame, "msg") : "已登录 · " + nickname;
                UpdateButtons();
                if (nickname.Length > 0) await RefreshLists();
                break;
            case "online_users":
                online.Clear();
                foreach (object user in ArrayField(frame, "users"))
                {
                    string name = Convert.ToString(user);
                    if (name.Length > 0 && name != nickname) online.Add(name);
                }
                if (scope.SelectedIndex == 1) UpdateTargets(target.Text);
                status.Text = "已登录 · " + nickname + " · " + (online.Count + 1) + " 人在线";
                break;
            case "group_changed":
                await SendFrame(TcpChatConnection.Frame("group_command", "action", "list"));
                break;
            case "group_result":
                string error = Field(frame, "error");
                if (error.Length > 0) { Append(error); break; }
                var action = Field(frame, "action");
                if (action == "list")
                {
                    groups.Clear();
                    foreach (object item in ArrayField(frame, "groups"))
                    {
                        var group = item as Dictionary<string, object>;
                        if (group != null) groups.Add(Field(group, "name"));
                    }
                    if (scope.SelectedIndex == 2) UpdateTargets(target.Text);
                }
                else if (action == "history") PrintHistory(frame);
                else
                {
                    Append("群组操作已处理 · " + Field(frame, "name") + " " + Field(frame, "status"));
                    await SendFrame(TcpChatConnection.Frame("group_command", "action", "list"));
                }
                break;
            case "dm_history":
                PrintHistory(frame);
                break;
            case "chat":
            case "dm":
            case "group_chat":
                PrintChat(frame);
                break;
            case "system":
            case "error":
                Append(Field(frame, "msg"));
                if (type == "error")
                {
                    awaitingAuth = false;
                    status.Text = Field(frame, "msg");
                    UpdateButtons();
                }
                break;
        }
    }

    private void PrintHistory(Dictionary<string, object> frame)
    {
        Append("历史记录");
        foreach (object item in ArrayField(frame, "messages"))
        {
            var chat = item as Dictionary<string, object>;
            if (chat != null) PrintChat(chat);
        }
    }

    private void PrintChat(Dictionary<string, object> frame)
    {
        string type = Field(frame, "type");
        string label = type == "dm" ? "私聊 → " + Field(frame, "to") :
                       type == "group_chat" ? "群 " + Field(frame, "group") : "全局";
        long timestamp;
        string time = long.TryParse(Field(frame, "ts"), out timestamp) && timestamp > 0 && timestamp < 253402300800000
            ? new DateTime(1970, 1, 1, 0, 0, 0, DateTimeKind.Utc).AddMilliseconds(timestamp).ToLocalTime().ToString("HH:mm")
            : DateTime.Now.ToString("HH:mm");
        Append(time + " [" + label + "] " + Field(frame, "from") + "：" + Field(frame, "text"));
    }

    private void Append(string text)
    {
        if (transcript.TextLength > 500000)
        {
            transcript.Select(0, 100000);
            transcript.SelectedText = "";
        }
        transcript.AppendText(text + Environment.NewLine);
        transcript.SelectionStart = transcript.TextLength;
        transcript.ScrollToCaret();
    }

    private void UpdateTargets(string selected)
    {
        target.Items.Clear();
        if (scope.SelectedIndex == 1) target.Items.AddRange(online.ToArray());
        if (scope.SelectedIndex == 2) target.Items.AddRange(groups.ToArray());
        if (selected.Length > 0 && scope.SelectedIndex > 0) target.Text = selected;
        else if (target.Items.Count > 0) target.SelectedIndex = 0;
        else target.Text = "";
        UpdateButtons();
    }

    private async Task RefreshLists()
    {
        await SendFrame(TcpChatConnection.Frame("online_users"));
        if (groupAccount) await SendFrame(TcpChatConnection.Frame("group_command", "action", "list"));
    }

    private async Task RequestHistory()
    {
        if (scope.SelectedIndex == 1 && target.Text.Trim().Length > 0)
            await SendFrame(TcpChatConnection.Frame("dm_history", "peer", target.Text.Trim()));
        else if (scope.SelectedIndex == 2 && target.Text.Trim().Length > 0)
            await SendFrame(TcpChatConnection.Frame("group_command", "action", "history", "name", target.Text.Trim()));
        else Append("请选择私聊对象或群组。公共大厅历史可在网页客户端查看。");
    }

    private async Task SendMessage()
    {
        if (busy || nickname.Length == 0) return;
        string text = message.Text.Trim();
        if (text.Length == 0) return;
        var frame = text.StartsWith("/") ? GroupCommand(text) : ChatMessage(text);
        if (frame == null) return;
        busy = true;
        UpdateButtons();
        try { if (await SendFrame(frame)) message.Clear(); }
        finally { busy = false; if (!IsDisposed) UpdateButtons(); }
    }

    private Dictionary<string, object> ChatMessage(string text)
    {
        string destination = target.Text.Trim();
        if (scope.SelectedIndex != 0 && destination.Length == 0)
        {
            status.Text = "请先选择发送目标。";
            return null;
        }
        string id = Guid.NewGuid().ToString("N");
        if (scope.SelectedIndex == 1)
            return TcpChatConnection.Frame("dm", "to", destination, "text", text, "msg_id", id);
        if (scope.SelectedIndex == 2)
            return TcpChatConnection.Frame("group_chat", "group", destination, "text", text, "msg_id", id);
        return TcpChatConnection.Frame("chat", "text", text, "msg_id", id);
    }

    private Dictionary<string, object> GroupCommand(string text)
    {
        var pieces = text.Split(new[] { ' ' }, 2, StringSplitOptions.RemoveEmptyEntries);
        if (pieces[0] == "/groups") return TcpChatConnection.Frame("group_command", "action", "list");
        if (pieces.Length == 2)
        {
            string name = pieces[1].Trim();
            switch (pieces[0])
            {
                case "/create": return TcpChatConnection.Frame("group_command", "action", "create", "name", name);
                case "/apply": return TcpChatConnection.Frame("group_command", "action", "apply", "name", name,
                                                            "reason", "申请加入群聊");
                case "/approve":
                    var request = name.Split(new[] { '|' }, 2);
                    if (request.Length == 2 && request[0].Trim().Length > 0 && request[1].Trim().Length > 0)
                        return TcpChatConnection.Frame("group_command", "action", "approve", "name", request[0].Trim(),
                                                      "target", request[1].Trim());
                    break;
            }
        }
        status.Text = "指令用法见「群组命令」。";
        return null;
    }

    private async Task<bool> SendFrame(Dictionary<string, object> frame)
    {
        var active = connection;
        if (active == null || nickname.Length == 0) return false;
        try { await Write(active, frame); return true; }
        catch (Exception ex)
        {
            if (connection == active) CloseConnection(ex.Message);
            return false;
        }
    }

    private static Task Write(TcpChatConnection active, Dictionary<string, object> frame)
    {
        return Task.Run(() => active.Send(frame));
    }
}
