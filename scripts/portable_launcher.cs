using System;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Reflection;
using System.Security.Cryptography;
using System.Threading;
using System.Windows.Forms;

internal static class PortableLauncher
{
    private const int DefaultPort = 8080;
    private const int TcpHttpPort = 18080;
    private const int DefaultTcpPort = 18090;
    private const string ResourceName = "Chatroom.Payload";

    [STAThread]
    private static int Main(string[] args)
    {
        try
        {
            if (args.Length == 2 && args[0] == "--extract")
            {
                Install(Path.GetFullPath(args[1]));
                return 0;
            }
            if (args.Length == 2 && args[0] == "--host")
            {
                int port;
                if (!int.TryParse(args[1], out port) || port < 1024 || port > 65535)
                    throw new ArgumentException("端口必须在 1024–65535 之间。");
                StartHost(port);
                return 0;
            }
            if (args.Length == 4 && args[0] == "--host-tcp")
            {
                int webPort, tcpPort;
                IPAddress bindAddress;
                if (!int.TryParse(args[1], out webPort) || !int.TryParse(args[2], out tcpPort) ||
                    webPort < 1024 || webPort > 65535 || tcpPort < 1024 || tcpPort > 65535 || webPort == tcpPort ||
                    !IPAddress.TryParse(args[3], out bindAddress) || bindAddress.AddressFamily != AddressFamily.InterNetwork)
                    throw new ArgumentException("请指定不同的 HTTP、TCP 端口以及要绑定的 IPv4 地址。");
                using (StartHost(webPort, tcpPort, bindAddress.ToString())) { }
                return 0;
            }
            if (args.Length != 0) return 2;
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            RunWindow();
            return 0;
        }
        catch (Exception ex)
        {
            if (args.Length == 0) MessageBox.Show(ex.Message, "Chatroom");
            else Console.Error.WriteLine(ex.Message);
            return 1;
        }
    }

    private static string InstallRoot()
    {
        var path = Environment.GetEnvironmentVariable("CHATROOM_PORTABLE_HOME");
        return string.IsNullOrWhiteSpace(path)
            ? Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "ChatroomStandalone")
            : Path.GetFullPath(path);
    }

    private static void Install(string root)
    {
        Directory.CreateDirectory(root);
        using (var installLock = File.Open(Path.Combine(root, ".install-lock"), FileMode.OpenOrCreate,
                                           FileAccess.ReadWrite, FileShare.None))
        using (var payload = Assembly.GetExecutingAssembly().GetManifestResourceStream(ResourceName))
        using (var hash = SHA256.Create())
        {
            if (payload == null) throw new InvalidDataException("安装包缺少应用文件。");
            var version = Convert.ToBase64String(hash.ComputeHash(payload));
            var marker = Path.Combine(root, ".payload-version");
            if (File.Exists(marker) && File.ReadAllText(marker) == version &&
                File.Exists(Path.Combine(root, "chatroom_server_v2.exe")) &&
                File.Exists(Path.Combine(root, "web", "index.html"))) return;

            payload.Position = 0;
            using (var archive = new ZipArchive(payload, ZipArchiveMode.Read))
            {
                var boundary = Path.GetFullPath(root).TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar;
                foreach (var entry in archive.Entries)
                {
                    var destination = Path.GetFullPath(Path.Combine(root, entry.FullName));
                    if (!destination.StartsWith(boundary, StringComparison.OrdinalIgnoreCase))
                        throw new InvalidDataException("安装包中存在无效路径。");
                    Directory.CreateDirectory(Path.GetDirectoryName(destination));
                    using (var source = entry.Open())
                    using (var output = File.Create(destination)) source.CopyTo(output);
                }
            }
            File.WriteAllText(marker, version);
        }
    }

    private static bool ChatroomReady(int port)
    {
        try
        {
            var request = WebRequest.CreateHttp("http://127.0.0.1:" + port + "/api/health");
            request.Proxy = null;
            request.Timeout = 650;
            using (var response = request.GetResponse())
            using (var reader = new StreamReader(response.GetResponseStream()))
            {
                var body = reader.ReadToEnd();
                return body.Contains("\"database_schema_version\"") && body.Contains("\"ai_configured\"");
            }
        }
        catch (WebException) { return false; }
    }

    private static bool TcpReady(string host, int port)
    {
        try
        {
            using (var client = TcpChatConnection.Connect(host, port, 400, 650))
            {
                client.Send(TcpChatConnection.Frame("online_users"));
                var reply = client.Read();
                object kind, message;
                return reply.TryGetValue("type", out kind) && Equals(kind, "error") &&
                       reply.TryGetValue("msg", out message) && Equals(message, "请先登录");
            }
        }
        catch (SocketException) { return false; }
        catch (IOException) { return false; }
        catch (ArgumentException) { return false; }
        catch (InvalidOperationException) { return false; }
    }

    private static Process StartHost(int port, int tcpPort = 0, string bindAddress = "127.0.0.1")
    {
        var probeHost = bindAddress == "0.0.0.0" ? "127.0.0.1" : bindAddress;
        if (ChatroomReady(port))
        {
            if (tcpPort == 0) return null;
            throw new InvalidOperationException("HTTP 端口已有聊天室运行。可用「原生 TCP 连接」连接已启动的房间。");
        }
        var root = InstallRoot();
        Install(root);
        var server = Process.Start(new ProcessStartInfo
        {
            FileName = Path.Combine(root, "chatroom_server_v2.exe"),
            Arguments = tcpPort == 0 ? port.ToString(System.Globalization.CultureInfo.InvariantCulture) :
                        string.Format(System.Globalization.CultureInfo.InvariantCulture,
                                      "--port {0} --tcp-port {1} --tcp-host {2}", port, tcpPort, bindAddress),
            WorkingDirectory = root,
            UseShellExecute = false,
            CreateNoWindow = true,
        });
        var deadline = DateTime.UtcNow.AddSeconds(10);
        while (!server.HasExited && DateTime.UtcNow < deadline)
        {
            if (ChatroomReady(port) && (tcpPort == 0 || TcpReady(probeHost, tcpPort))) return server;
            Thread.Sleep(150);
        }
        if (!server.HasExited) server.Kill();
        server.Dispose();
        throw new InvalidOperationException("本机服务启动失败。请检查端口是否被占用，或检查安装目录权限。");
    }

    private static Uri ParseAddress(string text)
    {
        var value = text.Trim();
        if (value.IndexOf("://", StringComparison.Ordinal) < 0) value = "http://" + value;
        Uri uri;
        if (!Uri.TryCreate(value, UriKind.Absolute, out uri) || string.IsNullOrEmpty(uri.Host) ||
            (uri.Scheme != "http" && uri.Scheme != "https") || !string.IsNullOrEmpty(uri.UserInfo))
            throw new ArgumentException("请输入有效地址，例如 192.168.1.20:8080。");
        return uri;
    }

    private static Uri ParseTcpAddress(string text)
    {
        var value = text.Trim();
        if (value.IndexOf("://", StringComparison.Ordinal) < 0) value = "tcp://" + value;
        Uri uri;
        if (!Uri.TryCreate(value, UriKind.Absolute, out uri) || uri.Scheme != "tcp" ||
            string.IsNullOrEmpty(uri.Host) || uri.HostNameType == UriHostNameType.IPv6 ||
            uri.Port == 0 || !string.IsNullOrEmpty(uri.UserInfo) || uri.AbsolutePath != "/" ||
            uri.Query.Length != 0 || uri.Fragment.Length != 0)
            throw new ArgumentException("请输入主机名或 IPv4 地址，例如 192.168.1.20:18090。");
        return uri;
    }

    private static void OpenAddress(Uri address)
    {
        var browser = new[]
        {
            Environment.GetFolderPath(Environment.SpecialFolder.ProgramFilesX86),
            Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles),
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
        }
        .Where(path => !string.IsNullOrEmpty(path))
        .SelectMany(path => new[]
        {
            Path.Combine(path, "Microsoft", "Edge", "Application", "msedge.exe"),
            Path.Combine(path, "Google", "Chrome", "Application", "chrome.exe"),
        })
        .FirstOrDefault(File.Exists);
        if (browser == null)
            throw new InvalidOperationException("请先安装 Microsoft Edge 或 Google Chrome，以打开聊天室窗口。");

        var profile = Path.Combine(InstallRoot(), "desktop_profile");
        Process.Start(new ProcessStartInfo
        {
            FileName = browser,
            Arguments = "--app=" + address.AbsoluteUri + " --no-first-run --window-size=1200,820 --user-data-dir=\"" + profile + "\"",
            UseShellExecute = false,
        });
    }

    private static string LocalAddresses(int port)
    {
        return string.Join("、", NetworkInterface.GetAllNetworkInterfaces()
            .Where(adapter => adapter.OperationalStatus == OperationalStatus.Up &&
                              adapter.NetworkInterfaceType != NetworkInterfaceType.Loopback)
            .SelectMany(adapter => adapter.GetIPProperties().UnicastAddresses)
            .Where(entry => entry.Address.AddressFamily == AddressFamily.InterNetwork &&
                            !entry.Address.ToString().StartsWith("169.254."))
            .Select(entry => entry.Address + ":" + port).Distinct());
    }

    private static void RunWindow()
    {
        using (var window = new Form
        {
            Text = "Chatroom · 便携版",
            ClientSize = new Size(520, 320),
            FormBorderStyle = FormBorderStyle.FixedDialog,
            MaximizeBox = false,
            StartPosition = FormStartPosition.CenterScreen,
            AutoScaleMode = AutoScaleMode.Dpi,
        })
        {
            var address = new TextBox { Left = 20, Top = 63, Width = 478 };
            var join = new Button { Text = "打开网页客户端", Left = 256, Top = 100, Width = 242, Height = 34 };
            var tcpJoin = new Button { Text = "原生 TCP 连接", Left = 20, Top = 100, Width = 224, Height = 34 };
            var host = new Button { Text = "网页开房", Left = 256, Top = 202, Width = 242, Height = 34 };
            var tcpHost = new Button { Text = "原生 TCP 开房", Left = 20, Top = 202, Width = 224, Height = 34 };
            var lanEnabled = new CheckBox { Left = 20, Top = 165, Width = 478,
                Text = "允许其他主机通过局域网连接原生 TCP" };
            var status = new Label { Left = 20, Top = 248, Width = 478, Height = 62,
                Text = "原生 TCP 默认端口 18090。局域网演示请使用测试账号。" };
            window.Controls.AddRange(new Control[]
            {
                new Label { Left = 20, Top = 22, Width = 478, Height = 34,
                    Text = "输入对方提供的主机地址和端口，例如 192.168.1.20:18090" },
                address, join, tcpJoin, host, tcpHost, lanEnabled, status,
            });
            window.AcceptButton = tcpJoin;
            tcpJoin.Click += delegate
            {
                try
                {
                    var remote = ParseTcpAddress(address.Text);
                    using (var client = new PortableTcpClient(remote.IdnHost, remote.Port < 0 ? DefaultTcpPort : remote.Port))
                        client.ShowDialog(window);
                }
                catch (Exception ex) { MessageBox.Show(window, ex.Message, "连接失败"); }
            };
            join.Click += delegate
            {
                try { OpenAddress(ParseAddress(address.Text)); }
                catch (Exception ex) { MessageBox.Show(window, ex.Message, "连接失败"); }
            };
            host.Click += async delegate
            {
                host.Enabled = false;
                status.Text = "正在启动本机服务…";
                try
                {
                    using (await System.Threading.Tasks.Task.Run(() => StartHost(DefaultPort))) { }
                    var local = new Uri("http://127.0.0.1:" + DefaultPort);
                    address.Text = local.AbsoluteUri;
                    var lan = LocalAddresses(DefaultPort);
                    status.Text = "本机服务运行中。局域网地址：" + (lan.Length == 0 ? "请用 ipconfig 查看" : lan);
                    OpenAddress(local);
                }
                catch (Exception ex) { status.Text = ex.Message; }
                finally { host.Enabled = true; }
            };
            tcpHost.Click += async delegate
            {
                tcpHost.Enabled = false;
                var share = lanEnabled.Checked;
                status.Text = "正在启动本机原生 TCP 服务…";
                try
                {
                    using (await System.Threading.Tasks.Task.Run(() => StartHost(
                        TcpHttpPort, DefaultTcpPort, share ? "0.0.0.0" : "127.0.0.1"))) { }
                    address.Text = "127.0.0.1:" + DefaultTcpPort;
                    var lan = share ? LocalAddresses(DefaultTcpPort) : address.Text;
                    status.Text = (share ? "发给同学的 TCP 地址：" : "本机 TCP 地址：") + lan;
                    using (var client = new PortableTcpClient("127.0.0.1", DefaultTcpPort))
                        client.ShowDialog(window);
                }
                catch (Exception ex) { status.Text = ex.Message; }
                finally { tcpHost.Enabled = true; }
            };
            Application.Run(window);
        }
    }
}
