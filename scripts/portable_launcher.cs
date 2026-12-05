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

    private static Process StartHost(int port)
    {
        if (ChatroomReady(port)) return null;
        var root = InstallRoot();
        Install(root);
        var server = Process.Start(new ProcessStartInfo
        {
            FileName = Path.Combine(root, "chatroom_server_v2.exe"),
            Arguments = port.ToString(System.Globalization.CultureInfo.InvariantCulture),
            WorkingDirectory = root,
            UseShellExecute = false,
            CreateNoWindow = true,
        });
        var deadline = DateTime.UtcNow.AddSeconds(10);
        while (!server.HasExited && DateTime.UtcNow < deadline)
        {
            if (ChatroomReady(port)) return server;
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

    private static string LocalAddresses()
    {
        return string.Join("、", NetworkInterface.GetAllNetworkInterfaces()
            .Where(adapter => adapter.OperationalStatus == OperationalStatus.Up &&
                              adapter.NetworkInterfaceType != NetworkInterfaceType.Loopback)
            .SelectMany(adapter => adapter.GetIPProperties().UnicastAddresses)
            .Where(entry => entry.Address.AddressFamily == AddressFamily.InterNetwork)
            .Select(entry => entry.Address + ":" + DefaultPort).Distinct());
    }

    private static void RunWindow()
    {
        using (var window = new Form
        {
            Text = "Chatroom · 便携版",
            ClientSize = new Size(460, 245),
            FormBorderStyle = FormBorderStyle.FixedDialog,
            MaximizeBox = false,
            StartPosition = FormStartPosition.CenterScreen,
            AutoScaleMode = AutoScaleMode.Dpi,
        })
        {
            var address = new TextBox { Left = 20, Top = 66, Width = 313 };
            var join = new Button { Text = "连接主机", Left = 343, Top = 63, Width = 95, Height = 29 };
            var host = new Button { Text = "在本机开房", Left = 20, Top = 115, Width = 126, Height = 31 };
            var status = new Label { Left = 20, Top = 161, Width = 418, Height = 66,
                Text = "加入已有聊天室需要对方的地址。两台设备请使用同一个服务器。" };
            window.Controls.AddRange(new Control[]
            {
                new Label { Left = 20, Top = 22, Width = 420, Height = 34,
                    Text = "输入服务端 IP 和端口，例如 192.168.1.20:8000" },
                address, join, host, status,
            });
            window.AcceptButton = join;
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
                    var lan = LocalAddresses();
                    status.Text = "本机服务运行中。局域网地址：" + (lan.Length == 0 ? "请用 ipconfig 查看" : lan);
                    OpenAddress(local);
                }
                catch (Exception ex) { status.Text = ex.Message; }
                finally { host.Enabled = true; }
            };
            Application.Run(window);
        }
    }
}
