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

    private async Task OpenPairingDialogAsync()
    {
        using var dialog = new PairingDialog(
            GetLanIp(),
            ServerPort,
            _pairingConfigured,
            _pairingSource,
            _pairingShadowedSources,
            PairingPath);
        if (dialog.ShowDialog() != DialogResult.OK)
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
        StopServer();
        _notifyIcon.Visible = false;
        _notifyIcon.Dispose();
        _http.Dispose();
        CloseServerLog();
        ExitThread();
    }
}

internal static class PairingHelpers
{
    public static (string TokenserverUrl, string BridgeUrl, string CombinedText) FormatLanUrls(string lanIp, int port)
    {
        string ip = string.IsNullOrWhiteSpace(lanIp) ? "127.0.0.1" : lanIp.Trim();
        string bridgeUrl = $"http://{ip}:{port}";
        string tokenserverUrl = $"{bridgeUrl}/api/tokens";
        string combined = $"{tokenserverUrl}\r\n{bridgeUrl}";
        return (tokenserverUrl, bridgeUrl, combined);
    }

    public static bool IsValidHexKey(string? value)
    {
        if (string.IsNullOrEmpty(value) || value.Length != 64)
        {
            return false;
        }
        foreach (char c in value)
        {
            bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
            if (!hex) return false;
        }
        return true;
    }

    public static bool TryExtractPairingKey(string? rawInput, out string hexKey)
    {
        hexKey = string.Empty;
        if (string.IsNullOrWhiteSpace(rawInput))
        {
            return false;
        }

        string trimmed = rawInput.Trim();
        if (IsValidHexKey(trimmed))
        {
            hexKey = trimmed.ToLowerInvariant();
            return true;
        }

        if (trimmed.StartsWith('{'))
        {
            try
            {
                using var doc = JsonDocument.Parse(trimmed);
                if (doc.RootElement.ValueKind == JsonValueKind.Object)
                {
                    foreach (string field in new[] { "k", "pairing_key", "key" })
                    {
                        if (doc.RootElement.TryGetProperty(field, out var prop) &&
                            prop.ValueKind == JsonValueKind.String)
                        {
                            string candidate = (prop.GetString() ?? string.Empty).Trim();
                            if (IsValidHexKey(candidate))
                            {
                                hexKey = candidate.ToLowerInvariant();
                                return true;
                            }
                        }
                    }
                }
            }
            catch (JsonException)
            {
                return false;
            }
        }

        return false;
    }

    public static void SavePairingKeyAtomic(string targetPath, string hexKey)
    {
        if (!IsValidHexKey(hexKey))
        {
            throw new ArgumentException("Formato de chave de pareamento inválido.", nameof(hexKey));
        }
        string? dir = Path.GetDirectoryName(targetPath);
        if (!string.IsNullOrEmpty(dir))
        {
            Directory.CreateDirectory(dir);
        }
        string payload = JsonSerializer.Serialize(new Dictionary<string, string>
        {
            ["k"] = hexKey.ToLowerInvariant()
        });
        string tempPath = targetPath + ".tmp";
        File.WriteAllText(tempPath, payload, new UTF8Encoding(encoderShouldEmitUTF8Identifier: false));
        File.Move(tempPath, targetPath, overwrite: true);
    }

    public static string FormatOpenUsageStatus(bool connected, int accounts, string? error)
    {
        if (connected)
        {
            return $"OpenUsage: conectado ({accounts} contas)";
        }

        return error switch
        {
            "not_checked" => "OpenUsage: verificando...",
            "not_paired" => "OpenUsage: não pareado (fallback ativo)",
            "http_401" => "OpenUsage: token inválido (HTTP 401)",
            "bridge_unavailable" => "OpenUsage: bridge indisponível (fallback ativo)",
            "too_large" => "OpenUsage: resposta muito grande (fallback ativo)",
            string s when s.StartsWith("http_", StringComparison.Ordinal) => $"OpenUsage: erro HTTP ({s[5..]})",
            _ => "OpenUsage: indisponível (fallback ativo)"
        };
    }

    public static bool IsOverrideSource(string? source) =>
        source is "env" or "env_file" or "cli_file";

    public static string FormatPairingStatus(bool configured, string? source)
    {
        if (!configured)
        {
            return "Pareamento: pendente";
        }

        return source switch
        {
            "app_data" => "Pareamento: configurado (bandeja)",
            "local_state" => "Pareamento: configurado (legado)",
            "env" => "Pareamento: sobrescrito (variável de ambiente)",
            "env_file" => "Pareamento: sobrescrito (variável de ambiente)",
            "cli_file" => "Pareamento: sobrescrito (arquivo externo)",
            "static" => "Pareamento: configurado (estático)",
            _ => "Pareamento: configurado"
        };
    }

    public static string? FormatOverrideWarning(string? source) => source switch
    {
        "env" => "Substituição externa ativa: TOKENSERVER_PAIRING_KEY tem prioridade sobre pairing.json. Remova a variável para usar a chave salva aqui.",
        "env_file" => "Substituição externa ativa: TOKENSERVER_KEY_FILE tem prioridade sobre pairing.json. Remova a variável para usar a chave salva aqui.",
        "cli_file" => "Substituição externa ativa: --pairing-key-file tem prioridade sobre pairing.json. Remova o argumento para usar a chave salva aqui.",
        _ => null
    };

    public static string FormatPostSaveOverrideBalloon(string? source) => source switch
    {
        "env" => "Chave salva em pairing.json, mas TOKENSERVER_PAIRING_KEY tem prioridade. Remova a variável de ambiente para usar esta chave.",
        "env_file" => "Chave salva em pairing.json, mas TOKENSERVER_KEY_FILE tem prioridade. Remova a variável de ambiente para usar esta chave.",
        "cli_file" => "Chave salva em pairing.json, mas --pairing-key-file tem prioridade. Reinicie o servidor sem o argumento para usar esta chave.",
        _ => "Chave salva em pairing.json, mas uma substituição externa continua ativa."
    };

    public static (bool Configured, string Source, string[] ShadowedSources) ParsePairingPingStatus(
        JsonElement root,
        bool fallbackConfigured)
    {
        bool configured = fallbackConfigured;
        string source = fallbackConfigured ? "app_data" : "none";
        var shadowed = new List<string>();

        if (root.TryGetProperty("pairing", out var pairingEl) && pairingEl.ValueKind == JsonValueKind.Object)
        {
            if (pairingEl.TryGetProperty("configured", out var confEl) &&
                confEl.ValueKind is JsonValueKind.True or JsonValueKind.False)
            {
                configured = confEl.GetBoolean();
            }

            if (pairingEl.TryGetProperty("source", out var srcEl) && srcEl.ValueKind == JsonValueKind.String)
            {
                string rawSource = (srcEl.GetString() ?? string.Empty).Trim();
                source = string.IsNullOrEmpty(rawSource) ? (configured ? "unknown" : "none") : rawSource;
            }
            else
            {
                source = configured ? "unknown" : "none";
            }

            if (pairingEl.TryGetProperty("shadowed_sources", out var shadowedEl) &&
                shadowedEl.ValueKind == JsonValueKind.Array)
            {
                foreach (var item in shadowedEl.EnumerateArray())
                {
                    if (item.ValueKind == JsonValueKind.String)
                    {
                        string val = (item.GetString() ?? string.Empty).Trim();
                        if (!string.IsNullOrEmpty(val))
                        {
                            shadowed.Add(val);
                        }
                    }
                }
            }
        }

        return (configured, source, shadowed.ToArray());
    }
}

internal sealed class PairingDialog : Form
{
    private readonly string _pairingPath;
    private readonly TextBox _txtKey;
    private readonly Label _lblValidation;
    private readonly Button _btnSave;
    private string _validatedKey = string.Empty;

    private static readonly Color BgSurface = Color.FromArgb(0x1F, 0x1F, 0x23);
    private static readonly Color BgLowest = Color.FromArgb(0x0E, 0x0E, 0x12);
    private static readonly Color BgLow = Color.FromArgb(0x1B, 0x1B, 0x1F);
    private static readonly Color BgWarningTint = Color.FromArgb(0x2F, 0x26, 0x1A);
    private static readonly Color BorderColor = Color.FromArgb(0x53, 0x44, 0x34);
    private static readonly Color BorderAmber = Color.FromArgb(0xB4, 0x53, 0x09);
    private static readonly Color TextPrimary = Color.FromArgb(0xE4, 0xE1, 0xE7);
    private static readonly Color TextMuted = Color.FromArgb(0xD8, 0xC3, 0xAD);
    private static readonly Color AccentAmber = Color.FromArgb(0xF5, 0x9E, 0x0B);
    private static readonly Color AccentTextDark = Color.FromArgb(0x2A, 0x17, 0x00);
    private static readonly Color WarningTextColor = Color.FromArgb(0xFD, 0xE6, 0x8A);
    private static readonly Color ValidColor = Color.FromArgb(0xFF, 0xC1, 0x74);
    private static readonly Color ErrorColor = Color.FromArgb(0xFF, 0xB4, 0xAB);

    public PairingDialog(
        string lanIp,
        int port,
        bool isPaired,
        string pairingSource,
        IReadOnlyList<string> shadowedSources,
        string pairingPath)
    {
        _ = shadowedSources;
        _pairingPath = pairingPath;
        var (tokenUrl, bridgeUrl, combinedUrls) = PairingHelpers.FormatLanUrls(lanIp, port);
        string? overrideWarning = PairingHelpers.FormatOverrideWarning(pairingSource);
        int bannerOffset = overrideWarning is not null ? 66 : 0;

        Text = "Parear placa na rede local";
        FormBorderStyle = FormBorderStyle.FixedDialog;
        StartPosition = FormStartPosition.CenterScreen;
        MaximizeBox = false;
        MinimizeBox = false;
        ShowInTaskbar = false;
        BackColor = BgSurface;
        ForeColor = TextPrimary;
        ClientSize = new Size(540, 442 + bannerOffset);
        Font = new Font("Segoe UI", 9.5f);

        var monoFont = new Font("Consolas", 9.5f);
        var titleFont = new Font("Segoe UI", 11.5f, FontStyle.Bold);
        var sectionFont = new Font("Segoe UI", 9.5f, FontStyle.Bold);
        var smallFont = new Font("Segoe UI", 8.5f);

        // Header
        var lblTitle = new Label
        {
            Text = "Parear placa na rede local",
            Font = titleFont,
            ForeColor = TextPrimary,
            AutoSize = true,
            Location = new Point(20, 16)
        };
        var lblSub = new Label
        {
            Text = $"LAN {lanIp}:{port} · {PairingHelpers.FormatPairingStatus(isPaired, pairingSource)}",
            Font = new Font("Consolas", 8.5f),
            ForeColor = TextMuted,
            AutoSize = true,
            Location = new Point(20, 40)
        };
        var headerLine = CreateDivider(66);

        // Step 1
        var lblStep1 = new Label
        {
            Text = "1. Endereços do PC para o portal da placa",
            Font = sectionFont,
            ForeColor = TextPrimary,
            AutoSize = true,
            Location = new Point(20, 82)
        };

        var lblToken = new Label
        {
            Text = "Tokenserver do PC",
            Font = smallFont,
            ForeColor = TextMuted,
            AutoSize = true,
            Location = new Point(20, 108)
        };
        var txtToken = CreateReadOnlyUrlBox(tokenUrl, monoFont, new Point(20, 126), 416);
        var btnCopyToken = CreateSecondaryButton("Copiar", new Point(444, 125), 76);
        btnCopyToken.Click += (_, _) => CopyWithFeedback(tokenUrl, btnCopyToken, "Copiar");

        var lblBridge = new Label
        {
            Text = "Ponte Lumen do PC",
            Font = smallFont,
            ForeColor = TextMuted,
            AutoSize = true,
            Location = new Point(20, 162)
        };
        var txtBridge = CreateReadOnlyUrlBox(bridgeUrl, monoFont, new Point(20, 180), 416);
        var btnCopyBridge = CreateSecondaryButton("Copiar", new Point(444, 179), 76);
        btnCopyBridge.Click += (_, _) => CopyWithFeedback(bridgeUrl, btnCopyBridge, "Copiar");

        var btnCopyBoth = CreateSecondaryButton("Copiar ambas as URLs", new Point(20, 218), 184);
        btnCopyBoth.Click += (_, _) => CopyWithFeedback(combinedUrls, btnCopyBoth, "Copiar ambas as URLs");

        var midLine = CreateDivider(262);

        // Step 2
        var lblStep2 = new Label
        {
            Text = "2. Chave de pareamento da placa",
            Font = sectionFont,
            ForeColor = TextPrimary,
            AutoSize = true,
            Location = new Point(20, 276)
        };

        Panel? warningBanner = null;
        if (overrideWarning is not null)
        {
            warningBanner = new Panel
            {
                Location = new Point(20, 300),
                Size = new Size(500, 56),
                BackColor = BgWarningTint
            };
            warningBanner.Paint += (_, e) =>
            {
                using var pen = new Pen(BorderAmber, 1f);
                e.Graphics.DrawRectangle(pen, 0, 0, warningBanner.Width - 1, warningBanner.Height - 1);
            };

            var lblWarnIcon = new Label
            {
                Text = "⚠",
                Font = new Font("Segoe UI", 11f, FontStyle.Bold),
                ForeColor = AccentAmber,
                AutoSize = true,
                Location = new Point(10, 10),
                BackColor = Color.Transparent
            };
            var lblWarnText = new Label
            {
                Text = overrideWarning,
                Font = smallFont,
                ForeColor = WarningTextColor,
                Location = new Point(36, 10),
                Size = new Size(452, 36),
                BackColor = Color.Transparent
            };
            warningBanner.Controls.Add(lblWarnIcon);
            warningBanner.Controls.Add(lblWarnText);
        }

        var lblHelp = new Label
        {
            Text = "Abra Pareamento na placa (sem precisar de MQTT) ou copie a chave no portal da placa.",
            Font = smallFont,
            ForeColor = TextMuted,
            Size = new Size(500, 18),
            Location = new Point(20, 298 + bannerOffset)
        };

        _txtKey = new TextBox
        {
            Location = new Point(20, 322 + bannerOffset),
            Size = new Size(500, 28),
            BackColor = BgLowest,
            ForeColor = TextPrimary,
            BorderStyle = BorderStyle.FixedSingle,
            Font = monoFont,
            PasswordChar = '•',
            MaxLength = 1024,
            PlaceholderText = "Cole a chave de 64 caracteres ou o JSON do QR"
        };
        _txtKey.TextChanged += (_, _) => ValidateInput();

        _lblValidation = new Label
        {
            Text = "Cole a chave hexadecimal de 64 caracteres ou o JSON do QR",
            Font = smallFont,
            ForeColor = TextMuted,
            Size = new Size(500, 18),
            Location = new Point(20, 354 + bannerOffset)
        };

        // Footer
        var footerPanel = new Panel
        {
            Dock = DockStyle.Bottom,
            Height = 58,
            BackColor = BgLow
        };
        var footerLine = new Panel
        {
            Dock = DockStyle.Top,
            Height = 1,
            BackColor = BorderColor
        };
        var btnCancel = CreateSecondaryButton("Cancelar", new Point(20, 14), 104);
        btnCancel.DialogResult = DialogResult.Cancel;

        _btnSave = new Button
        {
            Text = "Salvar chave",
            Location = new Point(406, 14),
            Size = new Size(114, 30),
            FlatStyle = FlatStyle.Flat,
            BackColor = AccentAmber,
            ForeColor = AccentTextDark,
            Font = sectionFont,
            Enabled = false,
            Cursor = Cursors.Hand
        };
        _btnSave.FlatAppearance.BorderSize = 0;
        _btnSave.Click += (_, _) => SaveKey();

        footerPanel.Controls.Add(footerLine);
        footerPanel.Controls.Add(btnCancel);
        footerPanel.Controls.Add(_btnSave);

        Controls.AddRange(new Control[]
        {
            lblTitle, lblSub, headerLine,
            lblStep1, lblToken, txtToken, btnCopyToken,
            lblBridge, txtBridge, btnCopyBridge, btnCopyBoth,
            midLine,
            lblStep2, lblHelp, _txtKey, _lblValidation,
            footerPanel
        });
        if (warningBanner is not null)
        {
            Controls.Add(warningBanner);
        }

        CancelButton = btnCancel;
        AcceptButton = _btnSave;
    }

    private static Panel CreateDivider(int y) => new()
    {
        Location = new Point(0, y),
        Size = new Size(540, 1),
        BackColor = BorderColor
    };

    private static TextBox CreateReadOnlyUrlBox(string text, Font font, Point location, int width) => new()
    {
        Text = text,
        ReadOnly = true,
        Location = location,
        Size = new Size(width, 26),
        BackColor = BgLowest,
        ForeColor = TextPrimary,
        BorderStyle = BorderStyle.FixedSingle,
        Font = font
    };

    private static Button CreateSecondaryButton(string text, Point location, int width)
    {
        var btn = new Button
        {
            Text = text,
            Location = location,
            Size = new Size(width, 28),
            FlatStyle = FlatStyle.Flat,
            BackColor = BgLow,
            ForeColor = TextPrimary,
            Cursor = Cursors.Hand
        };
        btn.FlatAppearance.BorderColor = BorderColor;
        btn.FlatAppearance.BorderSize = 1;
        return btn;
    }

    private static void CopyWithFeedback(string text, Button button, string originalLabel)
    {
        try
        {
            Clipboard.SetText(text);
            button.Text = "Copiado";
            var timer = new System.Windows.Forms.Timer { Interval = 1300 };
            timer.Tick += (_, _) =>
            {
                timer.Stop();
                timer.Dispose();
                if (!button.IsDisposed)
                {
                    button.Text = originalLabel;
                }
            };
            timer.Start();
        }
        catch
        {
        }
    }

    private void ValidateInput()
    {
        string raw = _txtKey.Text;
        if (string.IsNullOrWhiteSpace(raw))
        {
            _validatedKey = string.Empty;
            _btnSave.Enabled = false;
            _lblValidation.Text = "Cole a chave hexadecimal de 64 caracteres ou o JSON do QR";
            _lblValidation.ForeColor = TextMuted;
            return;
        }

        if (PairingHelpers.TryExtractPairingKey(raw, out string hexKey))
        {
            _validatedKey = hexKey;
            _btnSave.Enabled = true;
            _lblValidation.Text = "Formato válido · pronto para salvar";
            _lblValidation.ForeColor = ValidColor;
        }
        else
        {
            _validatedKey = string.Empty;
            _btnSave.Enabled = false;
            _lblValidation.Text = "Formato inválido · informe 64 caracteres hex ou o JSON do QR";
            _lblValidation.ForeColor = ErrorColor;
        }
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
}
