using System.Diagnostics;
using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Reflection;
using System.Runtime.InteropServices;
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

internal static class NativePortInspector
{
    private const int AfInet = 2;
    private const int TcpTableOwnerPidListener = 3;

    [DllImport("iphlpapi.dll", SetLastError = true)]
    private static extern uint GetExtendedTcpTable(
        IntPtr pTcpTable,
        ref int pdwSize,
        bool bOrder,
        int ulAf,
        int tableClass,
        uint reserved = 0);

    [StructLayout(LayoutKind.Sequential)]
    private struct MibTcpRowOwnerPid
    {
        public uint State;
        public uint LocalAddr;
        public uint LocalPort;
        public uint RemoteAddr;
        public uint RemotePort;
        public uint OwningPid;
    }

    public static PortOwnerInfo? TryGetTcpListenerOwner(int port)
    {
        if (!OperatingSystem.IsWindows())
        {
            return null;
        }

        try
        {
            int bufferSize = 0;
            _ = GetExtendedTcpTable(IntPtr.Zero, ref bufferSize, true, AfInet, TcpTableOwnerPidListener);
            if (bufferSize <= 0)
            {
                return null;
            }

            IntPtr tablePtr = Marshal.AllocHGlobal(bufferSize);
            try
            {
                uint ret = GetExtendedTcpTable(tablePtr, ref bufferSize, true, AfInet, TcpTableOwnerPidListener);
                if (ret != 0)
                {
                    return null;
                }

                int rowCount = Marshal.ReadInt32(tablePtr);
                IntPtr rowPtr = IntPtr.Add(tablePtr, sizeof(int));
                int rowSize = Marshal.SizeOf<MibTcpRowOwnerPid>();

                for (int i = 0; i < rowCount; i++)
                {
                    var row = Marshal.PtrToStructure<MibTcpRowOwnerPid>(rowPtr);
                    int localPort = ((int)(row.LocalPort & 0xFF) << 8) | (int)((row.LocalPort >> 8) & 0xFF);
                    if (localPort == port && row.OwningPid > 0)
                    {
                        int pid = unchecked((int)row.OwningPid);
                        string procName = TryGetProcessName(pid);
                        return new PortOwnerInfo(pid, procName);
                    }
                    rowPtr = IntPtr.Add(rowPtr, rowSize);
                }
            }
            finally
            {
                Marshal.FreeHGlobal(tablePtr);
            }
        }
        catch
        {
        }

        return null;
    }

    private static string TryGetProcessName(int pid)
    {
        try
        {
            using var proc = Process.GetProcessById(pid);
            return proc.ProcessName;
        }
        catch
        {
            return string.Empty;
        }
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
    private readonly WatchdogBackoff _watchdogBackoff = new();

    private readonly string _repoRoot;
    private readonly string _scriptPath;
    private TraySettings _settings;
    private Process? _serverProcess;
    private StreamWriter? _serverLog;
    private PairingDialog? _pairingDialog;
    private bool _userStopped;
    private bool _externalServerActive;
    private bool _pairingConfigured;
    private string _pairingSource = "none";
    private string[] _pairingShadowedSources = Array.Empty<string>();
    private string? _pairingKeyHint;
    private PortOwnerInfo? _portConflictOwner;
    private int _consecutiveFailures;
    private Task? _inFlightRefresh;
    private long _startupDeadline;
    private string _lastSummary = "Iniciando servidor...";

    private static readonly string DataDir = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "ProgramacaoPlaca");
    private static readonly string PairingPath = Path.Combine(DataDir, "pairing.json");
    private static readonly string SettingsPath = Path.Combine(DataDir, "tray-settings.json");
    private static readonly string LogPath = Path.Combine(DataDir, "logs", "tokenserver.log");

    public TrayAppContext()
    {
        _iconBase = LoadEmbeddedIcon("clawd.ico");
        _iconOn = LoadEmbeddedIcon("clawd_on.ico");
        _iconOff = LoadEmbeddedIcon("clawd_off.ico");

        (_repoRoot, _scriptPath) = ResolvePaths();
        _settings = TraySettingsStore.Load(SettingsPath);

        _http = new HttpClient { Timeout = TimeSpan.FromSeconds(5) };

        _itemStatus = new ToolStripMenuItem("● Iniciando servidor...") { Enabled = false };
        _itemPairing = new ToolStripMenuItem("Pareamento: verificando...") { Enabled = false };
        _itemAgentes = new ToolStripMenuItem("Agentes: aguardando...") { Enabled = false };
        _itemOpenUsage = new ToolStripMenuItem("OpenUsage: verificando...") { Enabled = false };

        var itemPairBoard = new ToolStripMenuItem("Parear placa...", null, (_, _) => OpenPairingDialog());
        itemPairBoard.Font = new Font(itemPairBoard.Font, FontStyle.Bold);
        var itemCopyLanUrls = new ToolStripMenuItem("Copiar URLs da rede local", null, (_, _) => CopyLanUrlsToClipboard());

        _itemRestart = new ToolStripMenuItem("Reiniciar servidor", null, (_, _) => RestartServer());
        _itemStartStop = new ToolStripMenuItem("Parar servidor", null, (_, _) => ToggleServer());

        var itemAdvanced = new ToolStripMenuItem("Avançado");
        itemAdvanced.DropDownItems.Add(new ToolStripMenuItem("Ver /api/agent-status", null, (_, _) => OpenUrl($"http://127.0.0.1:{ServerPort}/api/agent-status")));
        itemAdvanced.DropDownItems.Add(new ToolStripMenuItem("Ver /api/tokens", null, (_, _) => OpenUrl($"http://127.0.0.1:{ServerPort}/api/tokens")));
        itemAdvanced.DropDownItems.Add(new ToolStripSeparator());
        itemAdvanced.DropDownItems.Add(new ToolStripMenuItem("Abrir pasta do servidor", null, (_, _) => OpenUrl(_repoRoot)));
        itemAdvanced.DropDownItems.Add(new ToolStripMenuItem("Abrir log do servidor", null, (_, _) => OpenUrl(LogPath)));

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
        menu.Items.Add(itemAdvanced);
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
        _notifyIcon.DoubleClick += (_, _) => HandleTrayDoubleClick();

        StartServer();

        _pollTimer = new System.Windows.Forms.Timer { Interval = 4000 };
        _pollTimer.Tick += async (_, _) => await RefreshStatusAsync();
        _pollTimer.Start();
        _ = RefreshStatusAsync();
    }

    private void HandleTrayDoubleClick()
    {
        if (!_pairingConfigured)
        {
            OpenPairingDialog();
            return;
        }
        _notifyIcon.ShowBalloonTip(3500, "Programação Placa", _lastSummary, ToolTipIcon.Info);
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

    private static IReadOnlyList<LanAdapterInfo> DiscoverLanAdapters()
    {
        var snapshots = new List<LanInterfaceSnapshot>();
        try
        {
            foreach (var ni in NetworkInterface.GetAllNetworkInterfaces())
            {
                try
                {
                    var ipProps = ni.GetIPProperties();
                    var ipv4s = ipProps.UnicastAddresses
                        .Where(ua => ua.Address.AddressFamily == AddressFamily.InterNetwork)
                        .Select(ua => ua.Address.ToString())
                        .ToList();

                    bool hasGateway = ipProps.GatewayAddresses.Any(g =>
                        g.Address.AddressFamily == AddressFamily.InterNetwork &&
                        !IPAddress.Any.Equals(g.Address));

                    snapshots.Add(new LanInterfaceSnapshot(
                        ni.Id,
                        ni.Name,
                        ni.Description,
                        ni.NetworkInterfaceType,
                        ni.OperationalStatus,
                        ipv4s,
                        hasGateway));
                }
                catch
                {
                }
            }
        }
        catch
        {
        }

        return LanSelector.RankAdapters(snapshots);
    }

    private string GetLanIp()
    {
        var adapters = DiscoverLanAdapters();
        return LanSelector.ResolveEffectiveLanIp(adapters, _settings);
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

    private PortOwnerInfo? DetectExternalPortConflict()
    {
        if (!IsPortListening(ServerPort))
        {
            return null;
        }
        var owner = NativePortInspector.TryGetTcpListenerOwner(ServerPort);
        if (owner is not null && _serverProcess is not null && !_serverProcess.HasExited && owner.Pid == _serverProcess.Id)
        {
            return null;
        }
        return owner ?? new PortOwnerInfo(0, "outro processo");
    }

    private void StartServer(bool manualTrigger = false)
    {
        _userStopped = false;
        if (manualTrigger)
        {
            _watchdogBackoff.Reset();
            _consecutiveFailures = 0;
        }
        if (_serverProcess is not null && !_serverProcess.HasExited)
        {
            return;
        }
        if (IsPortListening(ServerPort))
        {
            // Outra instância pode ser um tokenserver externo ou um processo conflitante.
            // RefreshStatusAsync verifica /api/ping para diferenciar ambos.
            _portConflictOwner = DetectExternalPortConflict();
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
            _portConflictOwner = null;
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
        _portConflictOwner = null;
        _watchdogBackoff.Reset();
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
        StartServer(manualTrigger: true);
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
            StartServer(manualTrigger: true);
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

            var ping = PairingHelpers.TryParsePingStatus(pingJson, File.Exists(PairingPath));
            if (ping is null || !ping.Ok || (!string.IsNullOrEmpty(ping.Service) && !string.Equals(ping.Service, "lumen-bridge", StringComparison.OrdinalIgnoreCase)))
            {
                throw new InvalidOperationException("Resposta inesperada na porta 8737");
            }

            online = true;
            _startupDeadline = 0;
            _consecutiveFailures = 0;
            _portConflictOwner = null;
            _watchdogBackoff.Reset();

            bool isManagedRunning = _serverProcess is not null && !_serverProcess.HasExited;
            _externalServerActive = !isManagedRunning;
            var agentsJson = await _http.GetStringAsync($"http://127.0.0.1:{ServerPort}/api/agent-status");
            if (_userStopped || current != _serverProcess) return;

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
            _pairingConfigured = ping.Configured;
            _pairingSource = ping.Source;
            _pairingShadowedSources = ping.ShadowedSources ?? Array.Empty<string>();
            _pairingKeyHint = ping.KeyHint;
            _notifyIcon.Icon = _iconOn;
            if (isManagedRunning)
            {
                _itemStartStop.Text = "Parar servidor";
                _itemStartStop.Enabled = true;
                _itemRestart.Enabled = true;
                _itemStatus.Text = $"● Servidor ativo · {lanIp}:{ServerPort}";
            }
            else
            {
                _itemStartStop.Text = "Servidor externo ativo";
                _itemStartStop.Enabled = false;
                _itemRestart.Enabled = false;
                _itemStatus.Text = $"● Servidor ativo (externo) · {lanIp}:{ServerPort}";
            }
            _itemPairing.Text = FormatPairingMenuLabel(ping.Configured, ping.Source, ping.KeyHint);
            _itemAgentes.Text = $"Agentes: {total} ativo(s) (Claude {claude} · Codex {codex} · Agy {agy})";
            _itemOpenUsage.Text = PairingHelpers.FormatOpenUsageStatus(ping.OpenUsageConnected, ping.OpenUsageAccounts, ping.OpenUsageError);

            string tip = $"Placa Programação · Ativo ({total} agente(s))";
            _notifyIcon.Text = tip.Length > 63 ? tip[..63] : tip;
            _lastSummary = $"Servidor ativo em {lanIp}:{ServerPort}\n{_itemPairing.Text}\n{_itemAgentes.Text}\n{_itemOpenUsage.Text}";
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
                    _itemStatus.Text = "● Servidor ativo · dados indisponíveis";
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

            var conflictOwner = DetectExternalPortConflict();
            _portConflictOwner = conflictOwner;
            if (conflictOwner is not null)
            {
                string statusText = WatchdogBackoff.FormatConflictStatus(ServerPort, conflictOwner, _watchdogBackoff.PausedDueToPortConflict);
                UpdateUiPortConflict(statusText, conflictOwner);
                Watchdog(ex.GetType().Name, conflictOwner);
                if (_watchdogBackoff.PausedDueToPortConflict)
                {
                    UpdateUiPortConflict(WatchdogBackoff.FormatConflictStatus(ServerPort, conflictOwner, paused: true), conflictOwner);
                }
            }
            else
            {
                UpdateUiOffline("Sem resposta na porta 8737");
                Watchdog(ex.GetType().Name, portConflictOwner: null);
            }
        }
    }

    private static string FormatPairingMenuLabel(bool configured, string? source, string? keyHint)
    {
        string baseStatus = PairingHelpers.FormatPairingStatus(configured, source);
        if (!configured || string.IsNullOrWhiteSpace(keyHint))
        {
            return baseStatus;
        }
        return $"{baseStatus} · {keyHint}";
    }

    // Reinicia o servidor se ele caiu ou travou (exceto se o usuário parou ou se há conflito persistente de porta).
    private void Watchdog(string reason, PortOwnerInfo? portConflictOwner)
    {
        if (_userStopped) return;
        bool dead = _serverProcess is null || _serverProcess.HasExited;
        // Dê tempo ao Python para abrir a porta durante uma partida lenta.
        if (!dead && Environment.TickCount64 < _startupDeadline) return;

        bool hasPortConflict = portConflictOwner is not null;
        if (!hasPortConflict)
        {
            _consecutiveFailures++;
            if (!dead && _consecutiveFailures < 5) return;
        }

        var decision = _watchdogBackoff.Evaluate(DateTime.UtcNow, hasPortConflict);
        if (decision == WatchdogDecision.PausedForPortConflict)
        {
            WriteLog(_serverLog, $"--- {DateTime.Now:yyyy-MM-dd HH:mm:ss} watchdog pausado por conflito na porta {ServerPort} ({portConflictOwner?.DisplayText})");
            return;
        }
        if (decision == WatchdogDecision.Wait)
        {
            return;
        }

        if (!dead)
        {
            if (_serverLog != null) WriteLog(_serverLog, $"--- {DateTime.Now:yyyy-MM-dd HH:mm:ss} reinício após falhas de ping ({reason})");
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

    private void UpdateUiPortConflict(string statusText, PortOwnerInfo owner)
    {
        _externalServerActive = false;
        _itemStartStop.Text = "Tentar iniciar novamente";
        _itemStartStop.Enabled = true;
        _itemRestart.Enabled = false;
        _notifyIcon.Icon = _iconOff;
        _itemStatus.Text = $"● {statusText}";
        _itemPairing.Text = "Pareamento: —";
        _itemAgentes.Text = "Agentes: —";
        _itemOpenUsage.Text = "OpenUsage: —";
        string tip = $"Placa Programação · Conflito na porta {ServerPort}";
        _notifyIcon.Text = tip.Length > 63 ? tip[..63] : tip;
        _lastSummary = $"A porta {ServerPort} está em uso por {owner.DisplayText}.\nFeche esse aplicativo e clique em \"Tentar iniciar novamente\".";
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
            string lanIp = GetLanIp();
            var (_, _, combined) = PairingHelpers.FormatLanUrls(lanIp, ServerPort);
            Clipboard.SetText(combined);
            _notifyIcon.ShowBalloonTip(
                3000,
                "Programação Placa",
                $"URLs da rede local ({lanIp}:{ServerPort}) copiadas para a área de transferência.",
                ToolTipIcon.Info);
        }
        catch
        {
            _notifyIcon.ShowBalloonTip(
                4000,
                "Programação Placa",
                "Não foi possível acessar a área de transferência. Feche outros apps usando a área de transferência e tente novamente.",
                ToolTipIcon.Warning);
        }
    }

    private void OpenPairingDialog()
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
            return;
        }

        var adapters = DiscoverLanAdapters();
        var dialog = new PairingDialog(
            adapters,
            _settings,
            SettingsPath,
            ServerPort,
            _pairingConfigured,
            _pairingKeyHint,
            PairingPath,
            _http,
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

            _settings = dialog.UpdatedSettings;
            bool saved = dialog.DialogResult == DialogResult.OK;
            string? verifiedHint = dialog.VerifiedKeyHint;
            dialog.Dispose();

            if (!saved)
            {
                // Atualiza status caso o usuário tenha trocado o adaptador/IP antes de cancelar.
                _ = RefreshStatusAsync();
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
            if (!string.IsNullOrWhiteSpace(verifiedHint) && string.IsNullOrWhiteSpace(_pairingKeyHint))
            {
                _pairingKeyHint = verifiedHint;
            }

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
                string hintSuffix = !string.IsNullOrWhiteSpace(_pairingKeyHint) ? $" ({_pairingKeyHint})" : string.Empty;
                _notifyIcon.ShowBalloonTip(
                    3500,
                    "Programação Placa",
                    $"Pareamento ativo e verificado{hintSuffix}.",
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
    private readonly int _port;
    private readonly string _pairingPath;
    private readonly string _settingsPath;
    private readonly HttpClient? _http;
    private readonly IReadOnlyList<LanAdapterInfo> _adapters;
    private readonly bool _initialPaired;
    private readonly string _pairingSource;
    private readonly string? _initialKeyHint;
    private readonly Action<string> _setClipboardText;
    private readonly Func<bool> _clipboardContainsText;
    private readonly Func<string> _clipboardGetText;
    private readonly List<Font> _ownedFonts = new();
    private readonly Dictionary<Button, System.Windows.Forms.Timer> _feedbackTimers = new();

    private readonly TableLayoutPanel _rootLayout;
    private readonly FlowLayoutPanel _copyActionsFlow;
    private readonly Label _lblSub;
    private readonly ComboBox _cmbAdapters;
    private readonly LinkLabel _lnkManualIp;
    private readonly TextBox _txtManualIp;
    private readonly Label _lblManualIpError;
    private readonly TextBox _txtTokenUrl;
    private readonly TextBox _txtBridgeUrl;
    private readonly Button _btnCopyToken;
    private readonly Button _btnCopyBridge;
    private readonly Button _btnCopyBoth;
    private readonly Label _lblCopyFeedback;
    private readonly Label _lblHelp;
    private readonly TextBox _txtKey;
    private readonly Button _btnPaste;
    private readonly Button _btnToggleKey;
    private readonly Label _lblValidation;
    private readonly TableLayoutPanel _saveErrorBanner;
    private readonly Label _lblSaveError;
    private readonly Button _btnCancel;
    private readonly Button _btnSave;

    private bool _useManualIp;
    private bool _saving;
    private string _currentLanIp;
    private string _validatedKey = string.Empty;
    private bool _isKeyVisible;
    private bool _resourcesDisposed;

    internal static readonly Color BgSurface = Color.FromArgb(0x1C, 0x1B, 0x1A);
    internal static readonly Color BgInput = Color.FromArgb(0x14, 0x13, 0x12);
    internal static readonly Color BgControl = Color.FromArgb(0x20, 0x1F, 0x1E);
    internal static readonly Color BgControlHover = Color.FromArgb(0x2B, 0x2A, 0x29);
    internal static readonly Color BgWarningTint = Color.FromArgb(0x2F, 0x26, 0x1A);
    internal static readonly Color BgErrorTint = Color.FromArgb(0x31, 0x26, 0x24);
    internal static readonly Color BorderColor = Color.FromArgb(0x51, 0x45, 0x36);
    internal static readonly Color BorderAmber = Color.FromArgb(0xB4, 0x53, 0x09);
    internal static readonly Color BorderError = Color.FromArgb(0x66, 0x42, 0x3D);
    internal static readonly Color TextPrimary = Color.FromArgb(0xE6, 0xE2, 0xDF);
    internal static readonly Color TextMuted = Color.FromArgb(0xD5, 0xC4, 0xB1);
    internal static readonly Color WarningTextColor = Color.FromArgb(0xFD, 0xE6, 0x8A);
    internal static readonly Color AccentAmber = Color.FromArgb(0xE0, 0x9F, 0x3E);
    internal static readonly Color AccentAmberHover = Color.FromArgb(0xFF, 0xBA, 0x56);
    internal static readonly Color AccentLink = Color.FromArgb(0xFF, 0xBA, 0x56);
    internal static readonly Color AccentTextDark = Color.FromArgb(0x29, 0x18, 0x00);
    internal static readonly Color DisabledSaveBack = Color.FromArgb(0x2B, 0x2A, 0x29);
    internal static readonly Color DisabledSaveBorder = Color.FromArgb(0x51, 0x45, 0x36);
    internal static readonly Color DisabledSaveText = Color.FromArgb(0x9E, 0x8E, 0x7D);
    internal static readonly Color ValidColor = Color.FromArgb(0xFB, 0xB8, 0x8B);
    internal static readonly Color SuccessColor = Color.FromArgb(0xFF, 0xBA, 0x56);
    internal static readonly Color ErrorColor = Color.FromArgb(0xFF, 0xB4, 0xAB);

    internal const string CopySuccessMessage = "✓ Copiado para a área de transferência";
    internal const string CopyErrorMessage = "Não foi possível copiar para a área de transferência. Tente novamente ou selecione a URL manualmente.";
    internal const string InvalidManualIpMessage = "Informe um endereço IPv4 válido da sua rede local (ex.: 192.168.1.42).";
    internal const string ClipboardNoTextMessage = "A área de transferência não contém texto para colar.";
    internal const string ClipboardEmptyMessage = "A área de transferência está vazia.";
    internal const string ClipboardReadErrorMessage = "Não foi possível ler a área de transferência do Windows. Use Ctrl+V diretamente no campo da chave.";

    internal TableLayoutPanel RootLayout => _rootLayout;
    internal FlowLayoutPanel CopyActionsFlow => _copyActionsFlow;
    internal ComboBox AdaptersComboBox => _cmbAdapters;
    internal LinkLabel ManualIpLink => _lnkManualIp;
    internal TextBox ManualIpTextBox => _txtManualIp;
    internal Label ManualIpErrorLabel => _lblManualIpError;
    internal TextBox TokenUrlTextBox => _txtTokenUrl;
    internal TextBox BridgeUrlTextBox => _txtBridgeUrl;
    internal Button CopyTokenButton => _btnCopyToken;
    internal Button CopyBridgeButton => _btnCopyBridge;
    internal Button CopyBothButton => _btnCopyBoth;
    internal Label CopyFeedbackLabel => _lblCopyFeedback;
    internal TextBox KeyTextBox => _txtKey;
    internal Button PasteButton => _btnPaste;
    internal Button ToggleKeyButton => _btnToggleKey;
    internal Label ValidationLabel => _lblValidation;
    internal TableLayoutPanel SaveErrorBanner => _saveErrorBanner;
    internal Label SaveErrorLabel => _lblSaveError;
    internal Button CancelActionButton => _btnCancel;
    internal Button SaveButton => _btnSave;
    internal IReadOnlyList<Font> OwnedFonts => _ownedFonts;
    internal int ActiveFeedbackTimerCount => _feedbackTimers.Count;

    public TraySettings UpdatedSettings { get; }
    public string? VerifiedKeyHint { get; private set; }

    public PairingDialog(
        string lanIp,
        int port,
        bool isPaired,
        string pairingPath,
        Icon? appIcon = null,
        Action<string>? clipboardSetter = null,
        string pairingSource = "none",
        IReadOnlyList<string>? shadowedSources = null,
        Func<bool>? clipboardContainsText = null,
        Func<string>? clipboardGetter = null)
        : this(
            BuildSingleAdapterList(lanIp),
            new TraySettings { SelectedIp = string.IsNullOrWhiteSpace(lanIp) ? "127.0.0.1" : lanIp.Trim() },
            string.Empty,
            port,
            isPaired,
            currentKeyHint: null,
            pairingPath,
            httpClient: null,
            appIcon: appIcon,
            clipboardSetter: clipboardSetter,
            pairingSource: pairingSource,
            shadowedSources: shadowedSources,
            clipboardContainsText: clipboardContainsText,
            clipboardGetter: clipboardGetter)
    {
    }

    public PairingDialog(
        IReadOnlyList<LanAdapterInfo> adapters,
        TraySettings currentSettings,
        string settingsPath,
        int port,
        bool isPaired,
        string? currentKeyHint,
        string pairingPath,
        HttpClient? httpClient,
        Icon? appIcon = null,
        Action<string>? clipboardSetter = null,
        string pairingSource = "none",
        IReadOnlyList<string>? shadowedSources = null,
        Func<bool>? clipboardContainsText = null,
        Func<string>? clipboardGetter = null)
    {
        _ = shadowedSources;
        _adapters = adapters;
        _settingsPath = settingsPath;
        _port = port;
        _initialPaired = isPaired;
        _pairingSource = string.IsNullOrWhiteSpace(pairingSource) ? (isPaired ? "unknown" : "none") : pairingSource;
        _initialKeyHint = currentKeyHint;
        _pairingPath = pairingPath;
        _http = httpClient;
        _setClipboardText = clipboardSetter ?? Clipboard.SetText;
        _clipboardContainsText = clipboardContainsText ?? Clipboard.ContainsText;
        _clipboardGetText = clipboardGetter ?? Clipboard.GetText;

        UpdatedSettings = new TraySettings
        {
            SelectedIp = currentSettings.SelectedIp,
            ManualIp = currentSettings.ManualIp,
            UseManualIp = currentSettings.UseManualIp
        };
        _useManualIp = UpdatedSettings.UseManualIp && LanSelector.IsValidIpv4(UpdatedSettings.ManualIp);
        _currentLanIp = LanSelector.ResolveEffectiveLanIp(adapters, UpdatedSettings);
        string? overrideWarning = PairingHelpers.FormatOverrideWarning(_pairingSource);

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
        MinimumSize = new Size(560, 0);

        _rootLayout = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            ColumnCount = 1,
            RowCount = 5,
            BackColor = BgSurface,
            Margin = Padding.Empty,
            Padding = Padding.Empty
        };
        _rootLayout.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        for (int i = 0; i < 5; i++)
        {
            _rootLayout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        }

        // 1. Header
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
        _lblSub = new Label
        {
            Font = monoSmallFont,
            ForeColor = TextMuted,
            AutoSize = true,
            Dock = DockStyle.Fill,
            Margin = Padding.Empty
        };
        headerPanel.Controls.Add(lblTitle, 0, 0);
        headerPanel.Controls.Add(_lblSub, 0, 1);

        // 2. Body area
        var bodyPanel = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            ColumnCount = 1,
            BackColor = BgSurface,
            Padding = new Padding(24, 20, 24, 20),
            Margin = Padding.Empty
        };
        bodyPanel.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));

        // Step 1
        var lblStep1 = new Label
        {
            Text = "1. Endereços do PC para o portal da placa",
            Font = sectionFont,
            ForeColor = TextPrimary,
            AutoSize = true,
            Dock = DockStyle.Fill,
            Margin = new Padding(0, 0, 0, 10)
        };

        var adapterHeader = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            ColumnCount = 2,
            RowCount = 1,
            BackColor = BgSurface,
            Margin = new Padding(0, 0, 0, 4),
            Padding = Padding.Empty
        };
        adapterHeader.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        adapterHeader.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        adapterHeader.RowStyles.Add(new RowStyle(SizeType.AutoSize));

        var lblAdapter = new Label
        {
            Text = "Adaptador de rede local",
            Font = labelFont,
            ForeColor = TextMuted,
            AutoSize = true,
            Anchor = AnchorStyles.Left,
            Margin = Padding.Empty
        };
        _lnkManualIp = new LinkLabel
        {
            Text = _useManualIp ? "Usar adaptador detectado" : "Usar IP manual",
            Font = labelFont,
            AutoSize = true,
            LinkColor = AccentLink,
            ActiveLinkColor = AccentAmber,
            VisitedLinkColor = AccentLink,
            Anchor = AnchorStyles.Right,
            Margin = Padding.Empty
        };
        _lnkManualIp.LinkClicked += (_, _) => ToggleManualIpMode();
        adapterHeader.Controls.Add(lblAdapter, 0, 0);
        adapterHeader.Controls.Add(_lnkManualIp, 1, 0);

        _cmbAdapters = new ComboBox
        {
            Dock = DockStyle.Fill,
            DropDownStyle = ComboBoxStyle.DropDownList,
            BackColor = BgInput,
            ForeColor = TextPrimary,
            FlatStyle = FlatStyle.Flat,
            Font = baseFont,
            Margin = new Padding(0, 0, 0, 10),
            Visible = !_useManualIp
        };
        PopulateAdapters();
        _cmbAdapters.SelectedIndexChanged += (_, _) => OnAdapterSelectionChanged();

        _txtManualIp = new TextBox
        {
            Dock = DockStyle.Fill,
            BackColor = BgInput,
            ForeColor = TextPrimary,
            BorderStyle = BorderStyle.FixedSingle,
            Font = monoFont,
            MaxLength = 32,
            PlaceholderText = "Ex.: 192.168.1.42",
            Text = UpdatedSettings.ManualIp ?? _currentLanIp,
            Margin = new Padding(0, 0, 0, 10),
            Visible = _useManualIp
        };
        _txtManualIp.TextChanged += (_, _) => OnManualIpChanged();

        _lblManualIpError = new Label
        {
            Text = string.Empty,
            Font = labelFont,
            ForeColor = ErrorColor,
            AutoSize = true,
            Dock = DockStyle.Fill,
            Visible = false,
            Margin = new Padding(0, 0, 0, 10)
        };

        var lblToken = new Label
        {
            Text = "Tokenserver URL",
            Font = labelFont,
            ForeColor = TextMuted,
            AutoSize = true,
            Dock = DockStyle.Fill,
            Margin = new Padding(0, 0, 0, 4)
        };
        _txtTokenUrl = CreateReadOnlyUrlBox(string.Empty, monoFont);
        _btnCopyToken = CreateSecondaryButton("Copiar", baseFont, minWidth: 88);
        _btnCopyToken.Click += (_, _) => CopyWithFeedback(_txtTokenUrl.Text, _btnCopyToken, "Copiar");
        var tokenRow = CreateInputWithButtonRow(_txtTokenUrl, _btnCopyToken, bottomMargin: 12);

        var lblBridge = new Label
        {
            Text = "Bridge URL",
            Font = labelFont,
            ForeColor = TextMuted,
            AutoSize = true,
            Dock = DockStyle.Fill,
            Margin = new Padding(0, 0, 0, 4)
        };
        _txtBridgeUrl = CreateReadOnlyUrlBox(string.Empty, monoFont);
        _btnCopyBridge = CreateSecondaryButton("Copiar", baseFont, minWidth: 88);
        _btnCopyBridge.Click += (_, _) => CopyWithFeedback(_txtBridgeUrl.Text, _btnCopyBridge, "Copiar");
        var bridgeRow = CreateInputWithButtonRow(_txtBridgeUrl, _btnCopyBridge, bottomMargin: 12);

        _copyActionsFlow = new FlowLayoutPanel
        {
            Dock = DockStyle.Fill,
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            FlowDirection = FlowDirection.LeftToRight,
            WrapContents = true,
            BackColor = BgSurface,
            Margin = new Padding(0, 0, 0, 16),
            Padding = Padding.Empty
        };

        _btnCopyBoth = CreateSecondaryButton("Copiar as duas URLs", baseFont, minWidth: 160);
        _btnCopyBoth.Margin = new Padding(0, 0, 12, 0);
        _btnCopyBoth.Click += (_, _) =>
        {
            var (_, _, combinedUrls) = PairingHelpers.FormatLanUrls(_currentLanIp, _port);
            CopyWithFeedback(combinedUrls, _btnCopyBoth, "Copiar as duas URLs");
        };

        _lblCopyFeedback = new Label
        {
            Text = string.Empty,
            Font = labelFont,
            ForeColor = SuccessColor,
            AutoSize = true,
            Visible = false,
            MaximumSize = new Size(340, 0),
            Margin = new Padding(0, 6, 0, 0)
        };
        _copyActionsFlow.Controls.Add(_btnCopyBoth);
        _copyActionsFlow.Controls.Add(_lblCopyFeedback);

        var midLine = CreateDivider(new Padding(0, 0, 0, 16));

        // Step 2
        var lblStep2 = new Label
        {
            Text = "2. Chave de pareamento da placa",
            Font = sectionFont,
            ForeColor = TextPrimary,
            AutoSize = true,
            Dock = DockStyle.Fill,
            Margin = new Padding(0, 0, 0, 6)
        };

        var bannerIconFont = TrackFont(new Font("Segoe UI", 11f, FontStyle.Bold));
        TableLayoutPanel? warningBanner = null;
        if (overrideWarning is not null)
        {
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
                Font = bannerIconFont,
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

        _lblHelp = new Label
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

        _btnPaste = CreateSecondaryButton("Colar", baseFont, minWidth: 74);
        _btnPaste.Margin = new Padding(0, 0, 8, 0);
        _btnPaste.Click += (_, _) => PasteKeyFromClipboard();

        _btnToggleKey = CreateSecondaryButton("Mostrar", baseFont, minWidth: 88);
        _btnToggleKey.Click += (_, _) => ToggleKeyVisibility();

        var keyRow = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            ColumnCount = 3,
            RowCount = 1,
            BackColor = BgSurface,
            Padding = Padding.Empty,
            Margin = new Padding(0, 0, 0, 8)
        };
        keyRow.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        keyRow.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        keyRow.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        keyRow.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        keyRow.Controls.Add(_txtKey, 0, 0);
        keyRow.Controls.Add(_btnPaste, 1, 0);
        keyRow.Controls.Add(_btnToggleKey, 2, 0);

        _lblValidation = new Label
        {
            Text = PairingHelpers.EmptyKeyHint,
            Font = labelFont,
            ForeColor = TextMuted,
            AutoSize = true,
            Dock = DockStyle.Fill,
            Margin = Padding.Empty
        };

        _saveErrorBanner = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            ColumnCount = 2,
            RowCount = 1,
            BackColor = BgErrorTint,
            Padding = new Padding(10, 8, 10, 8),
            Margin = new Padding(0, 14, 0, 0),
            Visible = false
        };
        _saveErrorBanner.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        _saveErrorBanner.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        _saveErrorBanner.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        _saveErrorBanner.Paint += (_, e) =>
        {
            using var pen = new Pen(BorderError, 1f);
            e.Graphics.DrawRectangle(pen, 0, 0, _saveErrorBanner.Width - 1, _saveErrorBanner.Height - 1);
        };

        var lblSaveErrIcon = new Label
        {
            Text = "⚠",
            Font = bannerIconFont,
            ForeColor = ErrorColor,
            AutoSize = true,
            Margin = new Padding(0, 0, 8, 0),
            BackColor = Color.Transparent
        };
        _lblSaveError = new Label
        {
            Text = string.Empty,
            Font = labelFont,
            ForeColor = ErrorColor,
            AutoSize = true,
            Dock = DockStyle.Fill,
            MaximumSize = new Size(460, 0),
            Margin = Padding.Empty,
            BackColor = Color.Transparent
        };
        _saveErrorBanner.Controls.Add(lblSaveErrIcon, 0, 0);
        _saveErrorBanner.Controls.Add(_lblSaveError, 1, 0);

        int bodyRow = 0;
        void AddBodyRow(Control control)
        {
            bodyPanel.RowCount = bodyRow + 1;
            bodyPanel.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            bodyPanel.Controls.Add(control, 0, bodyRow++);
        }

        AddBodyRow(lblStep1);
        AddBodyRow(adapterHeader);
        AddBodyRow(_cmbAdapters);
        AddBodyRow(_txtManualIp);
        AddBodyRow(_lblManualIpError);
        AddBodyRow(lblToken);
        AddBodyRow(tokenRow);
        AddBodyRow(lblBridge);
        AddBodyRow(bridgeRow);
        AddBodyRow(_copyActionsFlow);
        AddBodyRow(midLine);
        AddBodyRow(lblStep2);
        if (warningBanner is not null)
        {
            AddBodyRow(warningBanner);
        }
        AddBodyRow(_lblHelp);
        AddBodyRow(keyRow);
        AddBodyRow(_lblValidation);
        AddBodyRow(_saveErrorBanner);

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
            Text = _http is not null ? "Salvar e verificar" : "Salvar chave",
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
        _btnSave.Click += async (_, _) => await SaveKeyAsync();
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

        RefreshLanUrlsDisplay();
        ApplyDpiWrappingWidths();
        ResumeLayout(performLayout: true);
    }

    private static IReadOnlyList<LanAdapterInfo> BuildSingleAdapterList(string lanIp)
    {
        string ip = string.IsNullOrWhiteSpace(lanIp) ? "127.0.0.1" : lanIp.Trim();
        return new[]
        {
            new LanAdapterInfo(
                "lan",
                "Rede local",
                "Endereço LAN",
                ip,
                HasDefaultGateway: true,
                IsVirtual: false,
                Score: 1000,
                IsRecommended: true)
        };
    }

    private Font TrackFont(Font font)
    {
        _ownedFonts.Add(font);
        return font;
    }

    protected override void OnDpiChanged(DpiChangedEventArgs e)
    {
        base.OnDpiChanged(e);
        ApplyDpiWrappingWidths();
    }

    internal void ApplyDpiWrappingWidths()
    {
        int contentWidth = LogicalToDeviceUnits(496);
        MinimumSize = new Size(LogicalToDeviceUnits(560), 0);
        _lblManualIpError.MaximumSize = new Size(contentWidth, 0);
        _lblHelp.MaximumSize = new Size(contentWidth, 0);
        _lblValidation.MaximumSize = new Size(contentWidth, 0);
        _lblCopyFeedback.MaximumSize = new Size(LogicalToDeviceUnits(340), 0);
        _lblSaveError.MaximumSize = new Size(LogicalToDeviceUnits(460), 0);
    }

    private void PopulateAdapters()
    {
        _cmbAdapters.Items.Clear();
        if (_adapters.Count == 0)
        {
            _cmbAdapters.Items.Add(new LanAdapterInfo(
                "loopback",
                "Localhost",
                "Nenhum adaptador LAN ativo encontrado",
                "127.0.0.1",
                HasDefaultGateway: false,
                IsVirtual: true,
                Score: 0,
                IsRecommended: false));
            _cmbAdapters.SelectedIndex = 0;
            return;
        }

        int selectedIdx = 0;
        for (int i = 0; i < _adapters.Count; i++)
        {
            _cmbAdapters.Items.Add(_adapters[i]);
            if (string.Equals(_adapters[i].IpAddress, _currentLanIp, StringComparison.Ordinal))
            {
                selectedIdx = i;
            }
        }
        _cmbAdapters.SelectedIndex = selectedIdx;
    }

    internal void ToggleManualIpMode()
    {
        _useManualIp = !_useManualIp;
        _cmbAdapters.Visible = !_useManualIp;
        _txtManualIp.Visible = _useManualIp;
        _lnkManualIp.Text = _useManualIp ? "Usar adaptador detectado" : "Usar IP manual";
        HideSaveError();

        if (_useManualIp)
        {
            if (string.IsNullOrWhiteSpace(_txtManualIp.Text))
            {
                _txtManualIp.Text = _currentLanIp;
            }
            OnManualIpChanged();
            _txtManualIp.Focus();
            _txtManualIp.SelectAll();
        }
        else
        {
            HideManualIpError();
            OnAdapterSelectionChanged();
        }
        PerformLayout();
    }

    private void OnAdapterSelectionChanged()
    {
        if (_useManualIp) return;
        if (_cmbAdapters.SelectedItem is LanAdapterInfo adapter)
        {
            _currentLanIp = adapter.IpAddress;
            UpdatedSettings.UseManualIp = false;
            UpdatedSettings.SelectedIp = adapter.IpAddress;
            PersistSettingsQuietly();
            HideSaveError();
            RefreshLanUrlsDisplay();
            UpdateSaveButtonEnabled();
        }
    }

    private void OnManualIpChanged()
    {
        if (!_useManualIp) return;
        HideSaveError();
        string candidate = _txtManualIp.Text.Trim();
        if (LanSelector.IsValidIpv4(candidate))
        {
            _currentLanIp = candidate;
            UpdatedSettings.UseManualIp = true;
            UpdatedSettings.ManualIp = candidate;
            PersistSettingsQuietly();
            HideManualIpError();
            RefreshLanUrlsDisplay();
        }
        else
        {
            ShowManualIpError(InvalidManualIpMessage);
        }
        UpdateSaveButtonEnabled();
    }

    private void PersistSettingsQuietly()
    {
        if (string.IsNullOrWhiteSpace(_settingsPath))
        {
            return;
        }
        try
        {
            TraySettingsStore.SaveAtomic(_settingsPath, UpdatedSettings);
        }
        catch
        {
        }
    }

    private void RefreshLanUrlsDisplay()
    {
        var (tokenUrl, bridgeUrl, _) = PairingHelpers.FormatLanUrls(_currentLanIp, _port);
        _txtTokenUrl.Text = tokenUrl;
        _txtBridgeUrl.Text = bridgeUrl;

        string statusPart = PairingHelpers.FormatPairingStatus(_initialPaired, _pairingSource);
        if (_initialPaired && !string.IsNullOrWhiteSpace(_initialKeyHint))
        {
            statusPart = $"{statusPart} · {_initialKeyHint}";
        }
        _lblSub.Text = $"LAN {_currentLanIp}:{_port} · {statusPart}";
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
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            MinimumSize = new Size(minWidth, 0),
            Padding = new Padding(12, 4, 12, 4),
            Margin = Padding.Empty,
            FlatStyle = FlatStyle.Flat,
            BackColor = BgControl,
            ForeColor = TextPrimary,
            Font = font,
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

    internal void PasteKeyFromClipboard()
    {
        try
        {
            if (!_clipboardContainsText())
            {
                ShowValidationError(ClipboardNoTextMessage);
                return;
            }
            string text = _clipboardGetText();
            if (string.IsNullOrWhiteSpace(text))
            {
                ShowValidationError(ClipboardEmptyMessage);
                return;
            }
            string trimmed = text.Trim();
            if (string.Equals(_txtKey.Text, trimmed, StringComparison.Ordinal))
            {
                ValidateInput();
            }
            else
            {
                _txtKey.Text = trimmed;
            }
        }
        catch
        {
            ShowValidationError(ClipboardReadErrorMessage);
        }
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
                    button.ForeColor = TextPrimary;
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

    private void ShowManualIpError(string message)
    {
        _txtManualIp.Margin = new Padding(0, 0, 0, 4);
        _lblManualIpError.Text = message;
        _lblManualIpError.ForeColor = ErrorColor;
        _lblManualIpError.Visible = true;
        PerformLayout();
    }

    private void HideManualIpError()
    {
        _txtManualIp.Margin = new Padding(0, 0, 0, 10);
        _lblManualIpError.Text = string.Empty;
        _lblManualIpError.Visible = false;
        PerformLayout();
    }

    private void ShowValidationError(string message)
    {
        _lblValidation.Text = message;
        _lblValidation.ForeColor = ErrorColor;
        PerformLayout();
    }

    private void ShowSaveError(string message)
    {
        _lblSaveError.Text = message;
        _lblSaveError.ForeColor = ErrorColor;
        _saveErrorBanner.Visible = true;
        PerformLayout();
    }

    private void HideSaveError()
    {
        if (!_saveErrorBanner.Visible && string.IsNullOrEmpty(_lblSaveError.Text))
        {
            return;
        }
        _lblSaveError.Text = string.Empty;
        _saveErrorBanner.Visible = false;
        PerformLayout();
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
        HideSaveError();
        var result = PairingHelpers.EvaluatePairingInput(_txtKey.Text);
        _validatedKey = result.ValidatedKey;
        _lblValidation.Text = result.Message;
        _lblValidation.ForeColor = result.State switch
        {
            PairingValidationState.Valid => ValidColor,
            PairingValidationState.Invalid => ErrorColor,
            _ => TextMuted
        };
        UpdateSaveButtonEnabled();
    }

    private void UpdateSaveButtonEnabled()
    {
        bool manualIpValid = !_useManualIp || LanSelector.IsValidIpv4(_txtManualIp.Text);
        ApplySaveButtonStyle(!_saving && !string.IsNullOrEmpty(_validatedKey) && manualIpValid);
    }

    internal async Task SaveKeyAsync()
    {
        if (_saving || string.IsNullOrEmpty(_validatedKey))
        {
            return;
        }

        string defaultSaveText = _http is not null ? "Salvar e verificar" : "Salvar chave";
        _saving = true;
        UpdateSaveButtonEnabled();
        _btnSave.Text = _http is not null ? "Verificando..." : "Salvando...";
        _btnCancel.Enabled = false;
        HideSaveError();

        string expectedHint = PairingHelpers.FormatKeyHint(_validatedKey);

        try
        {
            PairingHelpers.SavePairingKeyAtomic(_pairingPath, _validatedKey);
            PersistSettingsQuietly();
        }
        catch
        {
            // Nunca exibir a chave de pareamento em mensagens de erro.
            _saving = false;
            _btnSave.Text = defaultSaveText;
            _btnCancel.Enabled = true;
            UpdateSaveButtonEnabled();
            ShowSaveError("Não foi possível salvar o arquivo pairing.json. Verifique as permissões da pasta de dados.");
            return;
        }

        if (_http is null)
        {
            VerifiedKeyHint = expectedHint;
            DialogResult = DialogResult.OK;
            Close();
            return;
        }

        // 1. Verificar recarregamento da chave no servidor local (/api/ping)
        PingPairingStatus? localPing = null;
        for (int attempt = 0; attempt < 3; attempt++)
        {
            localPing = await TryFetchPingAsync($"http://127.0.0.1:{_port}/api/ping", TimeSpan.FromSeconds(2.5));
            if (localPing is not null &&
                localPing.Ok &&
                localPing.Configured &&
                string.Equals(localPing.KeyHint, expectedHint, StringComparison.OrdinalIgnoreCase))
            {
                break;
            }
            if (attempt < 2)
            {
                await Task.Delay(350);
            }
        }

        if (localPing is null || !localPing.Ok)
        {
            _saving = false;
            _btnSave.Text = defaultSaveText;
            _btnCancel.Enabled = true;
            UpdateSaveButtonEnabled();
            ShowSaveError($"Chave {expectedHint} salva em disco, mas o servidor local não respondeu em 127.0.0.1:{_port}. Verifique se o servidor está ativo e tente novamente.");
            return;
        }

        if (!localPing.Configured || !string.Equals(localPing.KeyHint, expectedHint, StringComparison.OrdinalIgnoreCase))
        {
            _saving = false;
            _btnSave.Text = defaultSaveText;
            _btnCancel.Enabled = true;
            UpdateSaveButtonEnabled();
            string loadedInfo = string.IsNullOrWhiteSpace(localPing.KeyHint) ? "nenhuma chave carregada" : $"chave ativa {localPing.KeyHint}";
            ShowSaveError($"Chave {expectedHint} salva, mas o servidor reportou {loadedInfo}. Reinicie o servidor ou verifique variáveis de ambiente.");
            return;
        }

        // 2. Testar acessibilidade local no IP LAN selecionado
        if (!string.Equals(_currentLanIp, "127.0.0.1", StringComparison.Ordinal))
        {
            var lanPing = await TryFetchPingAsync($"http://{_currentLanIp}:{_port}/api/ping", TimeSpan.FromSeconds(2.5));
            if (lanPing is null || !lanPing.Ok || !string.Equals(lanPing.KeyHint, expectedHint, StringComparison.OrdinalIgnoreCase))
            {
                _saving = false;
                _btnSave.Text = defaultSaveText;
                _btnCancel.Enabled = true;
                UpdateSaveButtonEnabled();
                ShowSaveError($"Chave {expectedHint} ativa no PC, mas {_currentLanIp}:{_port} não respondeu na rede local. Escolha outro adaptador ou verifique o Firewall do Windows.");
                return;
            }
        }

        VerifiedKeyHint = expectedHint;
        DialogResult = DialogResult.OK;
        Close();
    }

    private async Task<PingPairingStatus?> TryFetchPingAsync(string url, TimeSpan timeout)
    {
        if (_http is null)
        {
            return null;
        }
        try
        {
            using var cts = new CancellationTokenSource(timeout);
            using var resp = await _http.GetAsync(url, cts.Token);
            if (!resp.IsSuccessStatusCode)
            {
                return null;
            }
            string json = await resp.Content.ReadAsStringAsync(cts.Token);
            return PairingHelpers.TryParsePingStatus(json);
        }
        catch
        {
            return null;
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
