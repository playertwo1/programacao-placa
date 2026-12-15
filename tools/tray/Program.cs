using System.Diagnostics;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Reflection;
using System.Text;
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
    private readonly ToolStripMenuItem _itemPairing;
    private readonly ToolStripMenuItem _itemAgentes;
    private readonly ToolStripMenuItem _itemOpenUsage;
    private readonly ToolStripMenuItem _itemRestart;
    private readonly ToolStripMenuItem _itemStartStop;
    private readonly ToolStripMenuItem _itemAutoStart;

    private readonly System.Windows.Forms.Timer _pollTimer;
    private readonly HttpClient _http;

    private readonly string _repoRoot;
    private readonly string _scriptPath;
    private Process? _serverProcess;
    private StreamWriter? _serverLog;
    private PairingDialog? _pairingDialog;
    private bool _userStopped;
    private bool _externalServerActive;
    private bool _pairingConfigured;
    private string _pairingSource = "none";
    private string[] _pairingShadowedSources = Array.Empty<string>();
    private int _consecutiveFailures;
    private Task? _inFlightRefresh;
    private long _startupDeadline;
    private DateTime _nextRestartAllowed = DateTime.MinValue;
    private string _lastSummary = "Iniciando servidor...";

    private static readonly string DataDir = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "ProgramacaoPlaca");
    private static readonly string PairingPath = Path.Combine(DataDir, "pairing.json");
    private static readonly string LogPath = Path.Combine(DataDir, "logs", "tokenserver.log");

    public TrayAppContext()
    {
        _iconBase = LoadEmbeddedIcon("clawd.ico");
        _iconOn = LoadEmbeddedIcon("clawd_on.ico");
        _iconOff = LoadEmbeddedIcon("clawd_off.ico");

        (_repoRoot, _scriptPath) = ResolvePaths();

        _http = new HttpClient { Timeout = TimeSpan.FromSeconds(5) };

        _itemStatus = new ToolStripMenuItem("● Iniciando servidor...") { Enabled = false };
        _itemPairing = new ToolStripMenuItem("Pareamento: verificando...") { Enabled = false };
        _itemAgentes = new ToolStripMenuItem("Agentes: aguardando...") { Enabled = false };
        _itemOpenUsage = new ToolStripMenuItem("OpenUsage: verificando...") { Enabled = false };

        var itemPairBoard = new ToolStripMenuItem("Parear placa...", null, async (_, _) => await OpenPairingDialogAsync());
        var itemCopyLanUrls = new ToolStripMenuItem("Copiar URLs da rede local", null, (_, _) => CopyLanUrlsToClipboard());

        _itemRestart = new ToolStripMenuItem("Reiniciar servidor", null, (_, _) => RestartServer());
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
        menu.Items.Add(_itemPairing);
        menu.Items.Add(_itemAgentes);
        menu.Items.Add(_itemOpenUsage);
        menu.Items.Add(new ToolStripSeparator());
        menu.Items.Add(itemPairBoard);
        menu.Items.Add(itemCopyLanUrls);
        menu.Items.Add(new ToolStripSeparator());
        menu.Items.Add(_itemRestart);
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

        var installedCandidate = Path.Combine(DataDir, "tools", "tokenserver", "tokenserver.py");
        if (File.Exists(installedCandidate))
        {
            return (DataDir, installedCandidate);
        }

        var fallbackDir = Directory.Exists(DataDir) ? DataDir : AppContext.BaseDirectory;
        return (fallbackDir, string.Empty);
    }

    private static bool IsPortListening(int port)
    {
        try
        {
            var listeners = IPGlobalProperties.GetIPGlobalProperties().GetActiveTcpListeners();
            return listeners.Any(ep => ep.Port == port);
        }
        catch
        {
            return false;
        }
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
        if (IsPortListening(ServerPort))
        {
            return;
        }
        if (string.IsNullOrWhiteSpace(_scriptPath) || !File.Exists(_scriptPath))
        {
            UpdateUiOffline("tokenserver.py não encontrado (reinstale o app)");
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
            CloseServerLog();
            try
            {
                Directory.CreateDirectory(Path.GetDirectoryName(LogPath)!);
                if (File.Exists(LogPath) && new FileInfo(LogPath).Length > 2_000_000)
                {
                    File.Move(LogPath, LogPath + ".old", true);
                }
            }
            catch
            {
            }

            try
            {
                _serverLog = new StreamWriter(new FileStream(LogPath, FileMode.Append, FileAccess.Write, FileShare.ReadWrite | FileShare.Delete)) { AutoFlush = true };
                WriteLog(_serverLog, $"--- {DateTime.Now:yyyy-MM-dd HH:mm:ss} iniciando {python} {_scriptPath}");
            }
            catch
            {
                CloseServerLog();
            }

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
            _externalServerActive = false;
            _consecutiveFailures = 0;
            _startupDeadline = Environment.TickCount64 + 120_000;
            _itemStartStop.Text = "Parar servidor";
            _itemStartStop.Enabled = true;
            _itemRestart.Enabled = true;
        }
        catch (Exception ex)
        {
            CloseServerLog();
            UpdateUiOffline($"Falha ao iniciar: {ex.Message}");
        }
    }

    private void CloseServerLog()
    {
        var log = Interlocked.Exchange(ref _serverLog, null);
        if (log is null) return;
        try
        {
            lock (log) log.Dispose();
        }
        catch
        {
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
            CloseServerLog();
        }
        _externalServerActive = false;
        _itemStartStop.Text = "Iniciar servidor";
        _itemStartStop.Enabled = true;
        _itemRestart.Enabled = true;
        UpdateUiOffline("Servidor parado");
    }

    private void RestartServer()
    {
        if (_externalServerActive)
        {
            return;
        }
        StopServer();
        StartServer();
        _ = RefreshStatusAsync();
    }

    private void ToggleServer()
    {
        if (_externalServerActive)
        {
            return;
        }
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

    private async Task RefreshStatusAsync(bool waitIfBusy = false)
    {
        if (_userStopped) return;
        if (_inFlightRefresh is { IsCompleted: false } inFlight)
        {
            if (!waitIfBusy) return;
            try { await inFlight; } catch { }
            if (_userStopped) return;
        }
        var refreshTask = RefreshStatusCoreAsync();
        _inFlightRefresh = refreshTask;
        try
        {
            await refreshTask;
        }
        finally
        {
            if (ReferenceEquals(_inFlightRefresh, refreshTask))
            {
                _inFlightRefresh = null;
            }
        }
    }

    private async Task RefreshStatusCoreAsync()
    {
        if (_userStopped) return;
        var current = _serverProcess;
        bool online = false;
        try
        {
            var pingJson = await _http.GetStringAsync($"http://127.0.0.1:{ServerPort}/api/ping");
            if (_userStopped || current != _serverProcess) return;
            online = true;
            _startupDeadline = 0;
            _consecutiveFailures = 0;
            bool isManagedRunning = _serverProcess is not null && !_serverProcess.HasExited;
            _externalServerActive = !isManagedRunning;
            var agentsJson = await _http.GetStringAsync($"http://127.0.0.1:{ServerPort}/api/agent-status");
            if (_userStopped || current != _serverProcess) return;

            bool ouConnected = false;
            int ouAccounts = 0;
            string? ouError = null;
            bool pairingConfigured = File.Exists(PairingPath);
            string pairingSource = pairingConfigured ? "app_data" : "none";
            string[] pairingShadowed = Array.Empty<string>();
            using (var pingDoc = JsonDocument.Parse(pingJson))
            {
                (pairingConfigured, pairingSource, pairingShadowed) =
                    PairingHelpers.ParsePairingPingStatus(pingDoc.RootElement, pairingConfigured);
                if (pingDoc.RootElement.TryGetProperty("openusage", out var ou))
                {
                    ouConnected = ou.TryGetProperty("connected", out var c) && c.GetBoolean();
                    ouAccounts = ou.TryGetProperty("accounts", out var a) && a.TryGetInt32(out var n) ? n : 0;
                    if (ou.TryGetProperty("error", out var err) && err.ValueKind == JsonValueKind.String)
                    {
                        ouError = err.GetString();
                    }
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
            _pairingConfigured = pairingConfigured;
            _pairingSource = pairingSource;
            _pairingShadowedSources = pairingShadowed;
            _notifyIcon.Icon = _iconOn;
            if (isManagedRunning)
            {
                _itemStartStop.Text = "Parar servidor";
                _itemStartStop.Enabled = true;
                _itemRestart.Enabled = true;
                _itemStatus.Text = $"● Ativo · LAN {lanIp}:{ServerPort}";
            }
            else
            {
                _itemStartStop.Text = "Servidor externo ativo";
                _itemStartStop.Enabled = false;
                _itemRestart.Enabled = false;
                _itemStatus.Text = $"● Ativo (externo) · LAN {lanIp}:{ServerPort}";
            }
            _itemPairing.Text = PairingHelpers.FormatPairingStatus(pairingConfigured, pairingSource);
            _itemAgentes.Text = $"Agentes: {total} ativo(s) (Claude {claude} · Codex {codex} · Agy {agy})";
            _itemOpenUsage.Text = PairingHelpers.FormatOpenUsageStatus(ouConnected, ouAccounts, ouError);

            string tip = $"Placa Programação · Ativo ({total} agente(s))";
            _notifyIcon.Text = tip.Length > 63 ? tip[..63] : tip;
            _lastSummary = $"LAN {lanIp}:{ServerPort}\n{_itemPairing.Text}\n{_itemAgentes.Text}\n{_itemOpenUsage.Text}";
        }
        catch (Exception ex)
        {
            if (_userStopped || current != _serverProcess) return;
            if (online)
            {
                _notifyIcon.Icon = _iconOn;
                if (_externalServerActive)
                {
                    _itemStartStop.Text = "Servidor externo ativo";
                    _itemStartStop.Enabled = false;
                    _itemRestart.Enabled = false;
                    _itemStatus.Text = "● Ativo (externo) · dados indisponíveis";
                }
                else
                {
                    _itemStatus.Text = "Servidor ativo · dados indisponíveis";
                }
                _itemAgentes.Text = "Agentes: aguardando atualização";
                _notifyIcon.Text = "Placa Programação · aguardando dados";
                return;
            }
            _externalServerActive = false;
            if (string.IsNullOrWhiteSpace(_scriptPath) || !File.Exists(_scriptPath))
            {
                UpdateUiOffline("tokenserver.py não encontrado (reinstale o app)");
                return;
            }
            UpdateUiOffline("Sem resposta na porta 8737");
            Watchdog(ex.GetType().Name);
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
        CloseServerLog();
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
        _externalServerActive = false;
        _pairingConfigured = false;
        _pairingSource = "none";
        _pairingShadowedSources = Array.Empty<string>();
        bool isManagedRunning = _serverProcess is not null && !_serverProcess.HasExited;
        _itemStartStop.Text = isManagedRunning ? "Parar servidor" : "Iniciar servidor";
        _itemStartStop.Enabled = true;
        _itemRestart.Enabled = true;
        _notifyIcon.Icon = _iconOff;
        _itemStatus.Text = $"● Offline · {reason}";
        _itemPairing.Text = "Pareamento: —";
        _itemAgentes.Text = "Agentes: —";
        _itemOpenUsage.Text = "OpenUsage: —";
        _notifyIcon.Text = "Placa Programação · Offline";
        _lastSummary = reason;
    }

    private void CopyLanUrlsToClipboard()
    {
        try
        {
            var (_, _, combined) = PairingHelpers.FormatLanUrls(GetLanIp(), ServerPort);
            Clipboard.SetText(combined);
            _notifyIcon.ShowBalloonTip(
                3000,
                "Programação Placa",
                "URLs da rede local copiadas para a área de transferência.",
                ToolTipIcon.Info);
        }
        catch
        {
            _notifyIcon.ShowBalloonTip(
                4000,
                "Programação Placa",
                "Não foi possível copiar as URLs da rede local.",
                ToolTipIcon.Warning);
        }
    }

    private Task OpenPairingDialogAsync()
    {
        if (_pairingDialog is { IsDisposed: false } existing)
        {
            if (existing.WindowState == FormWindowState.Minimized)
            {
                existing.WindowState = FormWindowState.Normal;
            }
            existing.Show();
            existing.BringToFront();
            existing.Activate();
            return Task.CompletedTask;
        }

        var dialog = new PairingDialog(
            GetLanIp(),
            ServerPort,
            _pairingConfigured,
            PairingPath,
            _iconBase,
            pairingSource: _pairingSource,
            shadowedSources: _pairingShadowedSources);
        _pairingDialog = dialog;
        dialog.FormClosed += async (_, _) =>
        {
            if (ReferenceEquals(_pairingDialog, dialog))
            {
                _pairingDialog = null;
            }

            bool saved = dialog.DialogResult == DialogResult.OK;
            dialog.Dispose();

            if (!saved)
            {
                return;
            }

            if (_userStopped)
            {
                _notifyIcon.ShowBalloonTip(
                    3500,
                    "Programação Placa",
                    "Chave de pareamento salva em pairing.json. Inicie o servidor para aplicar.",
                    ToolTipIcon.Info);
                return;
            }

            await RefreshStatusAsync(waitIfBusy: true);

            if (PairingHelpers.IsOverrideSource(_pairingSource))
            {
                _notifyIcon.ShowBalloonTip(
                    5000,
                    "Programação Placa",
                    PairingHelpers.FormatPostSaveOverrideBalloon(_pairingSource),
                    ToolTipIcon.Warning);
            }
            else if (_pairingConfigured)
            {
                _notifyIcon.ShowBalloonTip(
                    3000,
                    "Programação Placa",
                    $"Chave de pareamento salva. {_itemPairing.Text}.",
                    ToolTipIcon.Info);
            }
            else
            {
                _notifyIcon.ShowBalloonTip(
                    4000,
                    "Programação Placa",
                    "Chave salva em pairing.json, mas não foi possível confirmar o pareamento no servidor.",
                    ToolTipIcon.Warning);
            }
        };
        dialog.Show();
        dialog.BringToFront();
        dialog.Activate();
        return Task.CompletedTask;
    }

    private void OpenUrl(string target)
    {
        if (string.IsNullOrWhiteSpace(target))
        {
            _notifyIcon.ShowBalloonTip(
                4000,
                "Não foi possível abrir",
                "O caminho ou endereço configurado está vazio.",
                ToolTipIcon.Warning);
            return;
        }

        bool isWebUrl = Uri.TryCreate(target, UriKind.Absolute, out var uri)
            && (uri.Scheme == Uri.UriSchemeHttp || uri.Scheme == Uri.UriSchemeHttps);
        if (!isWebUrl && !File.Exists(target) && !Directory.Exists(target))
        {
            _notifyIcon.ShowBalloonTip(
                4000,
                "Não foi possível abrir",
                $"O arquivo ou pasta não foi encontrado:\n{target}",
                ToolTipIcon.Warning);
            return;
        }

        try
        {
            Process.Start(new ProcessStartInfo(target) { UseShellExecute = true });
        }
        catch (Exception ex)
        {
            string motivo = string.IsNullOrWhiteSpace(ex.Message)
                ? "verifique se o destino existe ou se há um aplicativo associado."
                : ex.Message;
            _notifyIcon.ShowBalloonTip(
                4000,
                "Não foi possível abrir",
                $"Falha ao abrir {target}: {motivo}",
                ToolTipIcon.Warning);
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
        if (_pairingDialog is { IsDisposed: false } dialog)
        {
            _pairingDialog = null;
            dialog.Close();
            dialog.Dispose();
        }
        StopServer();
        _notifyIcon.Visible = false;
        _notifyIcon.Dispose();
        _iconBase.Dispose();
        _iconOn.Dispose();
        _iconOff.Dispose();
        _http.Dispose();
        CloseServerLog();
        ExitThread();
    }
}

internal sealed class PairingDialog : Form
{
    private readonly string _pairingPath;
    private readonly Action<string> _setClipboardText;
    private readonly List<Font> _ownedFonts = new();
    private readonly Dictionary<Button, System.Windows.Forms.Timer> _feedbackTimers = new();

    private readonly TableLayoutPanel _rootLayout;
    private readonly FlowLayoutPanel _copyActionsFlow;
    private readonly TextBox _txtTokenUrl;
    private readonly TextBox _txtBridgeUrl;
    private readonly Button _btnCopyToken;
    private readonly Button _btnCopyBridge;
    private readonly Button _btnCopyBoth;
    private readonly Label _lblCopyFeedback;
    private readonly TextBox _txtKey;
    private readonly Button _btnToggleKey;
    private readonly Label _lblValidation;
    private readonly Button _btnCancel;
    private readonly Button _btnSave;

    private string _validatedKey = string.Empty;
    private bool _isKeyVisible;
    private bool _resourcesDisposed;

    internal static readonly Color BgSurface = Color.FromArgb(0x1C, 0x1B, 0x1A);
    internal static readonly Color BgInput = Color.FromArgb(0x14, 0x13, 0x12);
    internal static readonly Color BgControl = Color.FromArgb(0x20, 0x1F, 0x1E);
    internal static readonly Color BgControlHover = Color.FromArgb(0x2B, 0x2A, 0x29);
    internal static readonly Color BgWarningTint = Color.FromArgb(0x2F, 0x26, 0x1A);
    internal static readonly Color BorderColor = Color.FromArgb(0x51, 0x45, 0x36);
    internal static readonly Color BorderAmber = Color.FromArgb(0xB4, 0x53, 0x09);
    internal static readonly Color TextPrimary = Color.FromArgb(0xE6, 0xE2, 0xDF);
    internal static readonly Color TextMuted = Color.FromArgb(0xD5, 0xC4, 0xB1);
    internal static readonly Color WarningTextColor = Color.FromArgb(0xFD, 0xE6, 0x8A);
    internal static readonly Color AccentAmber = Color.FromArgb(0xE0, 0x9F, 0x3E);
    internal static readonly Color AccentAmberHover = Color.FromArgb(0xFF, 0xBA, 0x56);
    internal static readonly Color AccentTextDark = Color.FromArgb(0x29, 0x18, 0x00);
    internal static readonly Color DisabledSaveBack = Color.FromArgb(0x2B, 0x2A, 0x29);
    internal static readonly Color DisabledSaveBorder = Color.FromArgb(0x51, 0x45, 0x36);
    internal static readonly Color DisabledSaveText = Color.FromArgb(0x9E, 0x8E, 0x7D);
    internal static readonly Color ValidColor = Color.FromArgb(0xFB, 0xB8, 0x8B);
    internal static readonly Color SuccessColor = Color.FromArgb(0xFF, 0xBA, 0x56);
    internal static readonly Color ErrorColor = Color.FromArgb(0xFF, 0xB4, 0xAB);

    internal const string CopySuccessMessage = "✓ Copiado para a área de transferência";
    internal const string CopyErrorMessage = "Não foi possível copiar para a área de transferência. Tente novamente ou selecione a URL manualmente.";

    internal TableLayoutPanel RootLayout => _rootLayout;
    internal FlowLayoutPanel CopyActionsFlow => _copyActionsFlow;
    internal TextBox TokenUrlTextBox => _txtTokenUrl;
    internal TextBox BridgeUrlTextBox => _txtBridgeUrl;
    internal Button CopyTokenButton => _btnCopyToken;
    internal Button CopyBridgeButton => _btnCopyBridge;
    internal Button CopyBothButton => _btnCopyBoth;
    internal Label CopyFeedbackLabel => _lblCopyFeedback;
    internal TextBox KeyTextBox => _txtKey;
    internal Button ToggleKeyButton => _btnToggleKey;
    internal Label ValidationLabel => _lblValidation;
    internal Button CancelActionButton => _btnCancel;
    internal Button SaveButton => _btnSave;
    internal IReadOnlyList<Font> OwnedFonts => _ownedFonts;
    internal int ActiveFeedbackTimerCount => _feedbackTimers.Count;

    public PairingDialog(
        string lanIp,
        int port,
        bool isPaired,
        string pairingPath,
        Icon? appIcon = null,
        Action<string>? clipboardSetter = null,
        string pairingSource = "none",
        IReadOnlyList<string>? shadowedSources = null)
    {
        _ = shadowedSources;
        _pairingPath = pairingPath;
        _setClipboardText = clipboardSetter ?? Clipboard.SetText;
        var (tokenUrl, bridgeUrl, combinedUrls) = PairingHelpers.FormatLanUrls(lanIp, port);
        string? overrideWarning = PairingHelpers.FormatOverrideWarning(pairingSource);

        SuspendLayout();

        Text = "Parear placa na rede local";
        FormBorderStyle = FormBorderStyle.FixedDialog;
        StartPosition = FormStartPosition.CenterScreen;
        MaximizeBox = false;
        MinimizeBox = false;
        ShowInTaskbar = true;
        Icon = appIcon ?? SystemIcons.Application;
        BackColor = BgSurface;
        ForeColor = TextPrimary;
        AutoScaleMode = AutoScaleMode.Dpi;
        AutoScaleDimensions = new SizeF(96F, 96F);
        AutoSize = true;
        AutoSizeMode = AutoSizeMode.GrowAndShrink;

        var baseFont = TrackFont(new Font("Segoe UI", 9.5f));
        var monoFont = TrackFont(new Font("Consolas", 9.5f));
        var monoSmallFont = TrackFont(new Font("Consolas", 8.75f));
        var titleFont = TrackFont(new Font("Segoe UI", 14f, FontStyle.Bold));
        var sectionFont = TrackFont(new Font("Segoe UI", 10.5f, FontStyle.Bold));
        var labelFont = TrackFont(new Font("Segoe UI", 9f));
        var buttonBoldFont = TrackFont(new Font("Segoe UI", 9.5f, FontStyle.Bold));

        Font = baseFont;

        _rootLayout = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            ColumnCount = 1,
            RowCount = 5,
            BackColor = BgSurface,
            Padding = Padding.Empty,
            Margin = Padding.Empty,
            MinimumSize = new Size(620, 0),
            MaximumSize = new Size(660, 0)
        };
        _rootLayout.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        _rootLayout.RowStyles.Add(new RowStyle(SizeType.AutoSize)); // Header
        _rootLayout.RowStyles.Add(new RowStyle(SizeType.Absolute, 1)); // Header divider
        _rootLayout.RowStyles.Add(new RowStyle(SizeType.AutoSize)); // Body
        _rootLayout.RowStyles.Add(new RowStyle(SizeType.Absolute, 1)); // Footer divider
        _rootLayout.RowStyles.Add(new RowStyle(SizeType.AutoSize)); // Footer

        // 1. Header area
        var headerPanel = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            ColumnCount = 1,
            RowCount = 2,
            BackColor = BgSurface,
            Padding = new Padding(24, 20, 24, 16),
            Margin = Padding.Empty
        };
        headerPanel.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        headerPanel.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        headerPanel.RowStyles.Add(new RowStyle(SizeType.AutoSize));

        var lblTitle = new Label
        {
            Text = "Parear placa na rede local",
            Font = titleFont,
            ForeColor = TextPrimary,
            AutoSize = true,
            Dock = DockStyle.Fill,
            Margin = new Padding(0, 0, 0, 4)
        };
        string displayIp = string.IsNullOrWhiteSpace(lanIp) ? "127.0.0.1" : lanIp.Trim();
        var lblSub = new Label
        {
            Text = $"LAN {displayIp}:{port} · {PairingHelpers.FormatPairingStatus(isPaired, pairingSource)}",
            Font = monoSmallFont,
            ForeColor = TextMuted,
            AutoSize = true,
            Dock = DockStyle.Fill,
            Margin = Padding.Empty
        };
        headerPanel.Controls.Add(lblTitle, 0, 0);
        headerPanel.Controls.Add(lblSub, 0, 1);

        // 2. Body area
        var bodyPanel = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            ColumnCount = 1,
            RowCount = 11,
            BackColor = BgSurface,
            Padding = new Padding(24, 20, 24, 20),
            Margin = Padding.Empty
        };
        bodyPanel.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        for (int i = 0; i < 11; i++)
        {
            bodyPanel.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        }

        // Section 1: PC LAN URLs
        var lblStep1 = new Label
        {
            Text = "1. Endereços do PC para o portal da placa",
            Font = sectionFont,
            ForeColor = TextPrimary,
            AutoSize = true,
            Dock = DockStyle.Fill,
            Margin = new Padding(0, 0, 0, 12)
        };

        var lblToken = new Label
        {
            Text = "Tokenserver do PC",
            Font = labelFont,
            ForeColor = TextMuted,
            AutoSize = true,
            Dock = DockStyle.Fill,
            Margin = new Padding(0, 0, 0, 4)
        };
        _txtTokenUrl = CreateReadOnlyUrlBox(tokenUrl, monoFont);
        _btnCopyToken = CreateSecondaryButton("Copiar", baseFont, minWidth: 88);
        _btnCopyToken.Click += (_, _) => CopyWithFeedback(tokenUrl, _btnCopyToken, "Copiar");
        var tokenRow = CreateInputWithButtonRow(_txtTokenUrl, _btnCopyToken, bottomMargin: 12);

        var lblBridge = new Label
        {
            Text = "Ponte Lumen do PC",
            Font = labelFont,
            ForeColor = TextMuted,
            AutoSize = true,
            Dock = DockStyle.Fill,
            Margin = new Padding(0, 0, 0, 4)
        };
        _txtBridgeUrl = CreateReadOnlyUrlBox(bridgeUrl, monoFont);
        _btnCopyBridge = CreateSecondaryButton("Copiar", baseFont, minWidth: 88);
        _btnCopyBridge.Click += (_, _) => CopyWithFeedback(bridgeUrl, _btnCopyBridge, "Copiar");
        var bridgeRow = CreateInputWithButtonRow(_txtBridgeUrl, _btnCopyBridge, bottomMargin: 14);

        _copyActionsFlow = new FlowLayoutPanel
        {
            Dock = DockStyle.Fill,
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            FlowDirection = FlowDirection.LeftToRight,
            WrapContents = true,
            BackColor = BgSurface,
            Margin = new Padding(0, 0, 0, 4),
            Padding = Padding.Empty
        };

        _btnCopyBoth = CreateSecondaryButton("Copiar ambas as URLs", baseFont, minWidth: 168);
        _btnCopyBoth.Margin = new Padding(0, 0, 10, 4);
        _btnCopyBoth.Click += (_, _) => CopyWithFeedback(combinedUrls, _btnCopyBoth, "Copiar ambas as URLs");

        _lblCopyFeedback = new Label
        {
            Text = string.Empty,
            Font = labelFont,
            ForeColor = SuccessColor,
            BackColor = BgControl,
            BorderStyle = BorderStyle.FixedSingle,
            AutoSize = true,
            MaximumSize = new Size(572, 0),
            Visible = false,
            Padding = new Padding(10, 5, 10, 5),
            Margin = new Padding(0, 1, 0, 4)
        };

        _copyActionsFlow.Controls.Add(_btnCopyBoth);
        _copyActionsFlow.Controls.Add(_lblCopyFeedback);

        var midLine = CreateDivider(new Padding(0, 14, 0, 18));

        // Section 2: Pairing Key
        var lblStep2 = new Label
        {
            Text = "2. Chave de pareamento da placa",
            Font = sectionFont,
            ForeColor = TextPrimary,
            AutoSize = true,
            Dock = DockStyle.Fill,
            Margin = new Padding(0, 0, 0, 6)
        };

        TableLayoutPanel? warningBanner = null;
        if (overrideWarning is not null)
        {
            var warnIconFont = TrackFont(new Font("Segoe UI", 11f, FontStyle.Bold));
            warningBanner = new TableLayoutPanel
            {
                Dock = DockStyle.Fill,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                ColumnCount = 2,
                RowCount = 1,
                BackColor = BgWarningTint,
                Padding = new Padding(10, 8, 10, 8),
                Margin = new Padding(0, 0, 0, 10)
            };
            warningBanner.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            warningBanner.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
            warningBanner.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            warningBanner.Paint += (_, e) =>
            {
                using var pen = new Pen(BorderAmber, 1f);
                e.Graphics.DrawRectangle(pen, 0, 0, warningBanner.Width - 1, warningBanner.Height - 1);
            };

            var lblWarnIcon = new Label
            {
                Text = "⚠",
                Font = warnIconFont,
                ForeColor = AccentAmber,
                AutoSize = true,
                Margin = new Padding(0, 0, 8, 0),
                BackColor = Color.Transparent
            };
            var lblWarnText = new Label
            {
                Text = overrideWarning,
                Font = labelFont,
                ForeColor = WarningTextColor,
                AutoSize = true,
                Dock = DockStyle.Fill,
                MaximumSize = new Size(460, 0),
                Margin = Padding.Empty,
                BackColor = Color.Transparent
            };
            warningBanner.Controls.Add(lblWarnIcon, 0, 0);
            warningBanner.Controls.Add(lblWarnText, 1, 0);
        }

        var lblHelp = new Label
        {
            Text = "Abra Pareamento na placa (sem precisar de MQTT) ou copie a chave no portal da placa.",
            Font = labelFont,
            ForeColor = TextMuted,
            AutoSize = true,
            Dock = DockStyle.Fill,
            Margin = new Padding(0, 0, 0, 10)
        };

        _txtKey = new TextBox
        {
            Anchor = AnchorStyles.Left | AnchorStyles.Right,
            BackColor = BgInput,
            ForeColor = TextPrimary,
            BorderStyle = BorderStyle.FixedSingle,
            Font = monoFont,
            PasswordChar = '•',
            UseSystemPasswordChar = false,
            MaxLength = 1024,
            PlaceholderText = "Cole a chave de 64 caracteres ou o JSON do QR",
            Margin = new Padding(0, 0, 8, 0)
        };
        _txtKey.TextChanged += (_, _) => ValidateInput();

        _btnToggleKey = CreateSecondaryButton("Mostrar", baseFont, minWidth: 88);
        _btnToggleKey.Click += (_, _) => ToggleKeyVisibility();
        var keyRow = CreateInputWithButtonRow(_txtKey, _btnToggleKey, bottomMargin: 8);

        _lblValidation = new Label
        {
            Text = PairingHelpers.EmptyKeyHint,
            Font = labelFont,
            ForeColor = TextMuted,
            AutoSize = true,
            Dock = DockStyle.Fill,
            Margin = Padding.Empty
        };

        int row = 0;
        bodyPanel.Controls.Add(lblStep1, 0, row++);
        bodyPanel.Controls.Add(lblToken, 0, row++);
        bodyPanel.Controls.Add(tokenRow, 0, row++);
        bodyPanel.Controls.Add(lblBridge, 0, row++);
        bodyPanel.Controls.Add(bridgeRow, 0, row++);
        bodyPanel.Controls.Add(_copyActionsFlow, 0, row++);
        bodyPanel.Controls.Add(midLine, 0, row++);
        bodyPanel.Controls.Add(lblStep2, 0, row++);
        if (warningBanner is not null)
        {
            bodyPanel.RowCount++;
            bodyPanel.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            bodyPanel.Controls.Add(warningBanner, 0, row++);
        }
        bodyPanel.Controls.Add(lblHelp, 0, row++);
        bodyPanel.Controls.Add(keyRow, 0, row++);
        bodyPanel.Controls.Add(_lblValidation, 0, row++);

        // 3. Docked Footer Bar
        var footerPanel = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            ColumnCount = 2,
            RowCount = 1,
            BackColor = BgControl,
            Padding = new Padding(24, 14, 24, 14),
            Margin = Padding.Empty
        };
        footerPanel.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50F));
        footerPanel.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50F));
        footerPanel.RowStyles.Add(new RowStyle(SizeType.AutoSize));

        _btnCancel = CreateSecondaryButton("Cancelar", baseFont, minWidth: 104);
        _btnCancel.BackColor = BgSurface;
        _btnCancel.Anchor = AnchorStyles.Left;
        _btnCancel.DialogResult = DialogResult.Cancel;
        _btnCancel.Click += (_, _) =>
        {
            DialogResult = DialogResult.Cancel;
            Close();
        };

        _btnSave = new Button
        {
            Text = "Salvar chave",
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            MinimumSize = new Size(124, 0),
            Padding = new Padding(16, 6, 16, 6),
            Margin = Padding.Empty,
            Anchor = AnchorStyles.Right,
            FlatStyle = FlatStyle.Flat,
            Font = buttonBoldFont,
            UseVisualStyleBackColor = false
        };
        _btnSave.Click += (_, _) => SaveKey();
        _btnSave.Paint += OnSaveButtonPaint;
        ApplySaveButtonStyle(enabled: false);

        footerPanel.Controls.Add(_btnCancel, 0, 0);
        footerPanel.Controls.Add(_btnSave, 1, 0);

        _rootLayout.Controls.Add(headerPanel, 0, 0);
        _rootLayout.Controls.Add(CreateDivider(Padding.Empty), 0, 1);
        _rootLayout.Controls.Add(bodyPanel, 0, 2);
        _rootLayout.Controls.Add(CreateDivider(Padding.Empty), 0, 3);
        _rootLayout.Controls.Add(footerPanel, 0, 4);

        Controls.Add(_rootLayout);

        CancelButton = _btnCancel;
        AcceptButton = _btnSave;

        ResumeLayout(performLayout: true);
    }

    private Font TrackFont(Font font)
    {
        _ownedFonts.Add(font);
        return font;
    }

    private static Panel CreateDivider(Padding margin) => new()
    {
        Dock = DockStyle.Fill,
        Height = 1,
        MinimumSize = new Size(0, 1),
        MaximumSize = new Size(0, 1),
        BackColor = BorderColor,
        Margin = margin
    };

    private static TextBox CreateReadOnlyUrlBox(string text, Font font) => new()
    {
        Text = text,
        ReadOnly = true,
        Anchor = AnchorStyles.Left | AnchorStyles.Right,
        BackColor = BgInput,
        ForeColor = TextPrimary,
        BorderStyle = BorderStyle.FixedSingle,
        Font = font,
        Margin = new Padding(0, 0, 8, 0)
    };

    private static Button CreateSecondaryButton(string text, Font font, int minWidth)
    {
        var btn = new Button
        {
            Text = text,
            Font = font,
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            MinimumSize = new Size(minWidth, 0),
            Padding = new Padding(12, 5, 12, 5),
            Margin = Padding.Empty,
            Anchor = AnchorStyles.Left | AnchorStyles.Right,
            FlatStyle = FlatStyle.Flat,
            BackColor = BgControl,
            ForeColor = TextPrimary,
            Cursor = Cursors.Hand,
            UseVisualStyleBackColor = false
        };
        btn.FlatAppearance.BorderColor = BorderColor;
        btn.FlatAppearance.BorderSize = 1;
        btn.FlatAppearance.MouseOverBackColor = BgControlHover;
        return btn;
    }

    private static TableLayoutPanel CreateInputWithButtonRow(TextBox textBox, Button button, int bottomMargin)
    {
        var row = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            ColumnCount = 2,
            RowCount = 1,
            BackColor = BgSurface,
            Padding = Padding.Empty,
            Margin = new Padding(0, 0, 0, bottomMargin)
        };
        row.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        row.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        row.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        row.Controls.Add(textBox, 0, 0);
        row.Controls.Add(button, 1, 0);
        return row;
    }

    internal void ToggleKeyVisibility()
    {
        _isKeyVisible = !_isKeyVisible;
        _txtKey.PasswordChar = _isKeyVisible ? '\0' : '•';
        _btnToggleKey.Text = _isKeyVisible ? "Ocultar" : "Mostrar";
    }

    internal void CopyWithFeedback(string text, Button button, string originalLabel)
    {
        try
        {
            _setClipboardText(text);
            button.Text = "Copiado";
            ShowCopyFeedback(CopySuccessMessage, isError: false);

            if (_feedbackTimers.Remove(button, out var existingTimer))
            {
                existingTimer.Stop();
                existingTimer.Dispose();
            }

            var timer = new System.Windows.Forms.Timer { Interval = 1300 };
            _feedbackTimers[button] = timer;
            timer.Tick += (_, _) =>
            {
                timer.Stop();
                _feedbackTimers.Remove(button);
                timer.Dispose();
                if (!IsDisposed && !button.IsDisposed)
                {
                    button.Text = originalLabel;
                }
            };
            timer.Start();
        }
        catch
        {
            if (_feedbackTimers.Remove(button, out var existingTimer))
            {
                existingTimer.Stop();
                existingTimer.Dispose();
            }
            if (!button.IsDisposed)
            {
                button.Text = originalLabel;
                button.Enabled = true;
            }
            ShowCopyFeedback(CopyErrorMessage, isError: true);
        }
    }

    private void ShowCopyFeedback(string message, bool isError)
    {
        _lblCopyFeedback.Text = message;
        _lblCopyFeedback.ForeColor = isError ? ErrorColor : SuccessColor;
        _lblCopyFeedback.Visible = true;
    }

    private void ApplySaveButtonStyle(bool enabled)
    {
        _btnSave.Enabled = enabled;
        if (enabled)
        {
            _btnSave.BackColor = AccentAmber;
            _btnSave.ForeColor = AccentTextDark;
            _btnSave.FlatAppearance.BorderSize = 0;
            _btnSave.FlatAppearance.MouseOverBackColor = AccentAmberHover;
            _btnSave.Cursor = Cursors.Hand;
        }
        else
        {
            _btnSave.BackColor = DisabledSaveBack;
            _btnSave.ForeColor = DisabledSaveText;
            _btnSave.FlatAppearance.BorderSize = 1;
            _btnSave.FlatAppearance.BorderColor = DisabledSaveBorder;
            _btnSave.FlatAppearance.MouseOverBackColor = DisabledSaveBack;
            _btnSave.Cursor = Cursors.Default;
        }
        _btnSave.Invalidate();
    }

    private void OnSaveButtonPaint(object? sender, PaintEventArgs e)
    {
        if (sender is not Button btn || btn.Enabled)
        {
            return;
        }

        using var bgBrush = new SolidBrush(DisabledSaveBack);
        e.Graphics.FillRectangle(bgBrush, btn.ClientRectangle);

        var borderRect = new Rectangle(0, 0, Math.Max(0, btn.Width - 1), Math.Max(0, btn.Height - 1));
        using var borderPen = new Pen(DisabledSaveBorder);
        e.Graphics.DrawRectangle(borderPen, borderRect);

        TextRenderer.DrawText(
            e.Graphics,
            btn.Text,
            btn.Font,
            btn.ClientRectangle,
            DisabledSaveText,
            TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine);
    }

    private void ValidateInput()
    {
        var result = PairingHelpers.EvaluatePairingInput(_txtKey.Text);
        _validatedKey = result.ValidatedKey;
        _lblValidation.Text = result.Message;
        _lblValidation.ForeColor = result.State switch
        {
            PairingValidationState.Valid => ValidColor,
            PairingValidationState.Invalid => ErrorColor,
            _ => TextMuted
        };
        ApplySaveButtonStyle(result.CanSave);
    }

    private void SaveKey()
    {
        if (string.IsNullOrEmpty(_validatedKey))
        {
            return;
        }
        try
        {
            PairingHelpers.SavePairingKeyAtomic(_pairingPath, _validatedKey);
            DialogResult = DialogResult.OK;
            Close();
        }
        catch
        {
            // Never expose the pairing key in any error dialog.
            MessageBox.Show(
                this,
                "Não foi possível salvar o arquivo pairing.json. Verifique as permissões da pasta de dados.",
                "Programação Placa",
                MessageBoxButtons.OK,
                MessageBoxIcon.Error);
        }
    }

    protected override void Dispose(bool disposing)
    {
        if (disposing && !_resourcesDisposed)
        {
            _resourcesDisposed = true;
            foreach (var timer in _feedbackTimers.Values)
            {
                timer.Stop();
                timer.Dispose();
            }
            _feedbackTimers.Clear();
        }

        base.Dispose(disposing);

        if (disposing)
        {
            foreach (var font in _ownedFonts)
            {
                font.Dispose();
            }
            _ownedFonts.Clear();
        }
    }
}
