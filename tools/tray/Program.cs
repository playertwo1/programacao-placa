using System.Diagnostics;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Reflection;
using System.Text.Json;
using Microsoft.Win32;

namespace ProgramacaoPlacaTray;

internal static class Program
{
    private const string MutexName = "ProgramacaoPlacaTray_SingleInstance_v1";

    [STAThread]
    private static void Main()
    {
        using var mutex = new Mutex(true, MutexName, out bool isNew);
        if (!isNew)
        {
            return;
        }

        ApplicationConfiguration.Initialize();
        Application.Run(new TrayAppContext());
    }
}

internal sealed class TrayAppContext : ApplicationContext
{
    private const int ServerPort = 8737;
    private const string RunRegistryPath = @"Software\Microsoft\Windows\CurrentVersion\Run";
    private const string RunValueName = "ProgramacaoPlacaTray";

    private readonly NotifyIcon _notifyIcon;
    private readonly Icon _iconBase;
    private readonly Icon _iconOn;
    private readonly Icon _iconOff;

    private readonly ToolStripMenuItem _itemStatus;
    private readonly ToolStripMenuItem _itemAgentes;
    private readonly ToolStripMenuItem _itemOpenUsage;
    private readonly ToolStripMenuItem _itemStartStop;
    private readonly ToolStripMenuItem _itemAutoStart;

    private readonly System.Windows.Forms.Timer _pollTimer;
    private readonly HttpClient _http;

    private readonly string _repoRoot;
    private readonly string _scriptPath;
    private Process? _serverProcess;
    private StreamWriter? _serverLog;
    private bool _userStopped;
    private int _consecutiveFailures;
    private bool _refreshing;
    private long _startupDeadline;
    private DateTime _nextRestartAllowed = DateTime.MinValue;
    private string _lastSummary = "Iniciando servidor...";

    private static readonly string DataDir = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "ProgramacaoPlaca");
    private static readonly string LogPath = Path.Combine(DataDir, "logs", "tokenserver.log");

    public TrayAppContext()
    {
        _iconBase = LoadEmbeddedIcon("clawd.ico");
        _iconOn = LoadEmbeddedIcon("clawd_on.ico");
        _iconOff = LoadEmbeddedIcon("clawd_off.ico");

        (_repoRoot, _scriptPath) = ResolvePaths();

        _http = new HttpClient { Timeout = TimeSpan.FromSeconds(5) };

        _itemStatus = new ToolStripMenuItem("● Iniciando servidor...") { Enabled = false };
        _itemAgentes = new ToolStripMenuItem("Agentes: aguardando...") { Enabled = false };
        _itemOpenUsage = new ToolStripMenuItem("OpenUsage: verificando...") { Enabled = false };

        var itemRestart = new ToolStripMenuItem("Reiniciar servidor", null, (_, _) => RestartServer());
        _itemStartStop = new ToolStripMenuItem("Parar servidor", null, (_, _) => ToggleServer());

        var itemOpenAgents = new ToolStripMenuItem("Ver /api/agent-status", null, (_, _) => OpenUrl($"http://127.0.0.1:{ServerPort}/api/agent-status"));
        var itemOpenTokens = new ToolStripMenuItem("Ver /api/tokens", null, (_, _) => OpenUrl($"http://127.0.0.1:{ServerPort}/api/tokens"));
        var itemOpenFolder = new ToolStripMenuItem("Abrir pasta do servidor", null, (_, _) => OpenUrl(_repoRoot));
        var itemOpenLog = new ToolStripMenuItem("Abrir log do servidor", null, (_, _) => OpenUrl(LogPath));

        _itemAutoStart = new ToolStripMenuItem("Iniciar com o Windows")
        {
            CheckOnClick = true,
            Checked = IsAutoStartEnabled()
        };
        _itemAutoStart.Click += (_, _) => SetAutoStart(_itemAutoStart.Checked);
        if (_itemAutoStart.Checked)
        {
            // Mantém o registro apontando para o exe atual (corrige caminhos antigos).
            SetAutoStart(true);
        }

        var itemExit = new ToolStripMenuItem("Sair", null, (_, _) => ExitApp());

        var menu = new ContextMenuStrip();
        menu.Items.Add(_itemStatus);
        menu.Items.Add(_itemAgentes);
        menu.Items.Add(_itemOpenUsage);
        menu.Items.Add(new ToolStripSeparator());
        menu.Items.Add(itemRestart);
        menu.Items.Add(_itemStartStop);
        menu.Items.Add(new ToolStripSeparator());
        menu.Items.Add(itemOpenAgents);
        menu.Items.Add(itemOpenTokens);
        menu.Items.Add(itemOpenFolder);
        menu.Items.Add(itemOpenLog);
        menu.Items.Add(new ToolStripSeparator());
        menu.Items.Add(_itemAutoStart);
        menu.Items.Add(itemExit);

        _notifyIcon = new NotifyIcon
        {
            Icon = _iconBase,
            Text = "Programação Placa · Iniciando...",
            ContextMenuStrip = menu,
            Visible = true
        };
        _notifyIcon.DoubleClick += (_, _) =>
        {
            _notifyIcon.ShowBalloonTip(3000, "Programação Placa", _lastSummary, ToolTipIcon.Info);
        };

        StartServer();

        _pollTimer = new System.Windows.Forms.Timer { Interval = 4000 };
        _pollTimer.Tick += async (_, _) => await RefreshStatusAsync();
        _pollTimer.Start();
        _ = RefreshStatusAsync();
    }

    private static Icon LoadEmbeddedIcon(string name)
    {
        var asm = Assembly.GetExecutingAssembly();
        using var stream = asm.GetManifestResourceStream(name);
        if (stream is null)
        {
            return SystemIcons.Application;
        }
        return new Icon(stream);
    }

    private static (string repoRoot, string scriptPath) ResolvePaths()
    {
        var dir = new DirectoryInfo(AppContext.BaseDirectory);
        for (int i = 0; i < 8 && dir is not null; i++)
        {
            var candidate = Path.Combine(dir.FullName, "tools", "tokenserver", "tokenserver.py");
            if (File.Exists(candidate))
            {
                return (dir.FullName, candidate);
            }
            dir = dir.Parent;
        }

        const string fallbackRoot = @"C:\Users\notefael\projetos\programacao-placa";
        return (fallbackRoot, Path.Combine(fallbackRoot, "tools", "tokenserver", "tokenserver.py"));
    }

    private static string GetLanIp()
    {
        try
        {
            foreach (var ni in NetworkInterface.GetAllNetworkInterfaces())
            {
                if (ni.OperationalStatus != OperationalStatus.Up) continue;
                if (ni.NetworkInterfaceType is NetworkInterfaceType.Loopback or NetworkInterfaceType.Tunnel) continue;
                foreach (var ua in ni.GetIPProperties().UnicastAddresses)
                {
                    if (ua.Address.AddressFamily == AddressFamily.InterNetwork)
                    {
                        var ip = ua.Address.ToString();
                        if (!ip.StartsWith("127.") && !ip.StartsWith("169.254.") && !ip.StartsWith("100."))
                        {
                            return ip;
                        }
                    }
                }
            }
        }
        catch
        {
        }
        return "127.0.0.1";
    }

    private static string? ResolvePython()
    {
        var candidates = new List<string>();
        var path = Environment.GetEnvironmentVariable("PATH") ?? "";
        foreach (var d in path.Split(Path.PathSeparator, StringSplitOptions.RemoveEmptyEntries))
        {
            if (d.Contains("WindowsApps", StringComparison.OrdinalIgnoreCase)) continue; // alias da Store
            candidates.Add(Path.Combine(d.Trim('"'), "python.exe"));
        }
        foreach (var root in new[]
        {
            Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Programs", "Python"),
            Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles)
        })
        {
            try
            {
                if (!Directory.Exists(root)) continue;
                foreach (var d in Directory.GetDirectories(root, "Python3*").OrderByDescending(x => x))
                {
                    candidates.Add(Path.Combine(d, "python.exe"));
                }
            }
            catch
            {
            }
        }
        return candidates.FirstOrDefault(File.Exists);
    }

    private void StartServer()
    {
        _userStopped = false;
        if (_serverProcess is not null && !_serverProcess.HasExited)
        {
            return;
        }
        if (!File.Exists(_scriptPath))
        {
            UpdateUiOffline("tokenserver.py não encontrado");
            return;
        }
        var python = ResolvePython();
        if (python is null)
        {
            UpdateUiOffline("Python não encontrado");
            return;
        }

        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(LogPath)!);
            if (File.Exists(LogPath) && new FileInfo(LogPath).Length > 2_000_000)
            {
                File.Move(LogPath, LogPath + ".old", true);
            }
            _serverLog?.Dispose();
            _serverLog = new StreamWriter(new FileStream(LogPath, FileMode.Append, FileAccess.Write, FileShare.ReadWrite)) { AutoFlush = true };
            _serverLog.WriteLine($"--- {DateTime.Now:yyyy-MM-dd HH:mm:ss} iniciando {python} {_scriptPath}");

            var psi = new ProcessStartInfo
            {
                FileName = python,
                Arguments = $"-u \"{_scriptPath}\" --host 0.0.0.0 --port {ServerPort}",
                WorkingDirectory = Path.GetDirectoryName(_scriptPath) ?? _repoRoot,
                UseShellExecute = false,
                CreateNoWindow = true,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
                WindowStyle = ProcessWindowStyle.Hidden
            };
            psi.Environment["PYTHONIOENCODING"] = "utf-8";
            var proc = new Process { StartInfo = psi, EnableRaisingEvents = true };
            var log = _serverLog;
            proc.OutputDataReceived += (_, e) => WriteLog(log, e.Data);
            proc.ErrorDataReceived += (_, e) => WriteLog(log, e.Data);
            proc.Exited += (_, _) => WriteLog(log, $"--- {DateTime.Now:yyyy-MM-dd HH:mm:ss} servidor saiu (código {SafeExitCode(proc)})");
            proc.Start();
            proc.BeginOutputReadLine();
            proc.BeginErrorReadLine();
            _serverProcess = proc;
            _consecutiveFailures = 0;
            _startupDeadline = Environment.TickCount64 + 120_000;
            _itemStartStop.Text = "Parar servidor";
        }
        catch (Exception ex)
        {
            UpdateUiOffline($"Falha ao iniciar: {ex.Message}");
        }
    }

    private static void WriteLog(StreamWriter? log, string? line)
    {
        if (log is null || line is null) return;
        try
        {
            lock (log) log.WriteLine(line);
        }
        catch
        {
        }
    }

    private static string SafeExitCode(Process p)
    {
        try { return p.ExitCode.ToString(); } catch { return "?"; }
    }

    private void StopServer()
    {
        _userStopped = true;
        try
        {
            if (_serverProcess is not null && !_serverProcess.HasExited)
            {
                _serverProcess.Kill(entireProcessTree: true);
                _serverProcess.WaitForExit(2000);
            }
        }
        catch
        {
        }
        finally
        {
            _serverProcess?.Dispose();
            _serverProcess = null;
        }
        _itemStartStop.Text = "Iniciar servidor";
        UpdateUiOffline("Servidor parado");
    }

    private void RestartServer()
    {
        StopServer();
        StartServer();
        _ = RefreshStatusAsync();
    }

    private void ToggleServer()
    {
        if (_serverProcess is not null && !_serverProcess.HasExited)
        {
            StopServer();
        }
        else
        {
            StartServer();
            _ = RefreshStatusAsync();
        }
    }

    private async Task RefreshStatusAsync()
    {
        if (_refreshing || _userStopped) return;
        _refreshing = true;
        var current = _serverProcess;
        bool online = false;
        try
        {
            var pingJson = await _http.GetStringAsync($"http://127.0.0.1:{ServerPort}/api/ping");
            if (_userStopped || current != _serverProcess) return;
            online = true;
            _startupDeadline = 0;
            _consecutiveFailures = 0;
            var agentsJson = await _http.GetStringAsync($"http://127.0.0.1:{ServerPort}/api/agent-status");
            if (_userStopped || current != _serverProcess) return;

            bool ouConnected = false;
            int ouAccounts = 0;
            using (var pingDoc = JsonDocument.Parse(pingJson))
            {
                if (pingDoc.RootElement.TryGetProperty("openusage", out var ou))
                {
                    ouConnected = ou.TryGetProperty("connected", out var c) && c.GetBoolean();
                    ouAccounts = ou.TryGetProperty("accounts", out var a) && a.TryGetInt32(out var n) ? n : 0;
                }
            }

            int claude = 0, codex = 0, agy = 0;
            using (var agDoc = JsonDocument.Parse(agentsJson))
            {
                if (agDoc.RootElement.TryGetProperty("agents", out var agents))
                {
                    claude = GetActiveCount(agents, "claude");
                    codex = GetActiveCount(agents, "codex");
                    agy = GetActiveCount(agents, "antigravity");
                }
            }

            int total = claude + codex + agy;
            string lanIp = GetLanIp();
            _notifyIcon.Icon = _iconOn;
            _itemStartStop.Text = (_serverProcess is not null && !_serverProcess.HasExited) ? "Parar servidor" : "Reiniciar servidor";
            _itemStatus.Text = $"● Ativo · LAN {lanIp}:{ServerPort}";
            _itemAgentes.Text = $"Agentes: {total} ativo(s) (Claude {claude} · Codex {codex} · Agy {agy})";
            _itemOpenUsage.Text = ouConnected
                ? $"OpenUsage: conectado ({ouAccounts} contas)"
                : "OpenUsage: fechado (fallback ativo)";

            string tip = $"Placa Programação · Ativo ({total} agente(s))";
            _notifyIcon.Text = tip.Length > 63 ? tip[..63] : tip;
            _lastSummary = $"LAN {lanIp}:{ServerPort}\n{_itemAgentes.Text}\n{_itemOpenUsage.Text}";
        }
        catch (Exception ex)
        {
            if (_userStopped || current != _serverProcess) return;
            if (online)
            {
                _notifyIcon.Icon = _iconOn;
                _itemStatus.Text = "Servidor ativo · dados indisponíveis";
                _itemAgentes.Text = "Agentes: aguardando atualização";
                _notifyIcon.Text = "Placa Programação · aguardando dados";
                return;
            }
            UpdateUiOffline("Sem resposta na porta 8737");
            Watchdog(ex.GetType().Name);
        }
        finally
        {
            _refreshing = false;
        }
    }

    // Reinicia o servidor se ele caiu ou travou (exceto se o usuário parou).
    private void Watchdog(string reason)
    {
        if (_userStopped) return;
        bool dead = _serverProcess is null || _serverProcess.HasExited;
        // Dê tempo ao Python para abrir a porta durante uma partida lenta.
        if (!dead && Environment.TickCount64 < _startupDeadline) return;
        _consecutiveFailures++;
        if (!dead && _consecutiveFailures < 5) return;
        if (DateTime.Now < _nextRestartAllowed) return;
        _nextRestartAllowed = DateTime.Now.AddSeconds(10);
        if (!dead)
        {
            if (_serverLog != null) WriteLog(_serverLog, $"--- {DateTime.Now:yyyy-MM-dd HH:mm:ss} reinício após 5 falhas de ping ({reason})");
            try { _serverProcess!.Kill(entireProcessTree: true); _serverProcess.WaitForExit(2000); } catch { }
        }
        _serverProcess?.Dispose();
        _serverProcess = null;
        _consecutiveFailures = 0;
        StartServer();
        _userStopped = false;
    }

    private static int GetActiveCount(JsonElement agents, string provider)
    {
        if (agents.TryGetProperty(provider, out var p) &&
            p.TryGetProperty("active_count", out var ac) &&
            ac.TryGetInt32(out var n))
        {
            return n;
        }
        return 0;
    }

    private void UpdateUiOffline(string reason)
    {
        _notifyIcon.Icon = _iconOff;
        _itemStatus.Text = $"● Offline · {reason}";
        _itemAgentes.Text = "Agentes: —";
        _itemOpenUsage.Text = "OpenUsage: —";
        _notifyIcon.Text = "Placa Programação · Offline";
        _lastSummary = reason;
    }

    private static void OpenUrl(string target)
    {
        try
        {
            Process.Start(new ProcessStartInfo(target) { UseShellExecute = true });
        }
        catch
        {
        }
    }

    private static bool IsAutoStartEnabled()
    {
        try
        {
            using var key = Registry.CurrentUser.OpenSubKey(RunRegistryPath, false);
            return key?.GetValue(RunValueName) is string s && !string.IsNullOrWhiteSpace(s);
        }
        catch
        {
            return false;
        }
    }

    private static void SetAutoStart(bool enable)
    {
        try
        {
            using var key = Registry.CurrentUser.OpenSubKey(RunRegistryPath, true);
            if (key is null) return;
            if (enable)
            {
                var exePath = Environment.ProcessPath;
                if (!string.IsNullOrWhiteSpace(exePath))
                {
                    key.SetValue(RunValueName, $"\"{exePath}\"");
                }
            }
            else
            {
                key.DeleteValue(RunValueName, false);
            }
        }
        catch
        {
        }
    }

    private void ExitApp()
    {
        _pollTimer.Stop();
        StopServer();
        _notifyIcon.Visible = false;
        _notifyIcon.Dispose();
        _http.Dispose();
        _serverLog?.Dispose();
        ExitThread();
    }
}
