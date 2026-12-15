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
    private bool _userStopped;
    private bool _externalServerActive;
    private bool _pairingConfigured;
    private string? _pairingKeyHint;
    private PortOwnerInfo? _portConflictOwner;
    private int _consecutiveFailures;
    private bool _refreshing;
    private long _startupDeadline;
    private string _lastSummary = "Iniciando servidor...";
    private PairingDialog? _activePairingDialog;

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
            _itemPairing.Text = FormatPairingMenuLabel(ping.Configured, ping.KeyHint);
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
        finally
        {
            _refreshing = false;
        }
    }

    private static string FormatPairingMenuLabel(bool configured, string? keyHint)
    {
        if (!configured)
        {
            return "Pareamento: pendente";
        }
        return !string.IsNullOrWhiteSpace(keyHint)
            ? $"Pareamento: configurado ({keyHint})"
            : "Pareamento: configurado";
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
        if (_activePairingDialog is not null && !_activePairingDialog.IsDisposed)
        {
            _activePairingDialog.Activate();
            return;
        }

        var adapters = DiscoverLanAdapters();
        using var dialog = new PairingDialog(
            adapters,
            _settings,
            SettingsPath,
            ServerPort,
            _pairingConfigured,
            _pairingKeyHint,
            PairingPath,
            _http);
        _activePairingDialog = dialog;
        try
        {
            var result = dialog.ShowDialog();
            _settings = dialog.UpdatedSettings;
            if (result == DialogResult.OK)
            {
                _pairingConfigured = true;
                _pairingKeyHint = dialog.VerifiedKeyHint;
                _itemPairing.Text = FormatPairingMenuLabel(true, _pairingKeyHint);
                string hintSuffix = !string.IsNullOrWhiteSpace(_pairingKeyHint) ? $" ({_pairingKeyHint})" : string.Empty;
                _notifyIcon.ShowBalloonTip(
                    3500,
                    "Programação Placa",
                    $"Pareamento ativo e verificado{hintSuffix}.",
                    ToolTipIcon.Info);
                _ = RefreshStatusAsync();
            }
            else
            {
                // Atualiza status caso o usuário tenha trocado o adaptador/IP antes de cancelar.
                _ = RefreshStatusAsync();
            }
        }
        finally
        {
            _activePairingDialog = null;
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

internal sealed class PairingDialog : Form
{
    private readonly int _port;
    private readonly string _pairingPath;
    private readonly string _settingsPath;
    private readonly HttpClient _http;
    private readonly IReadOnlyList<LanAdapterInfo> _adapters;
    private readonly bool _initialPaired;
    private readonly string? _initialKeyHint;

    private readonly Label _lblSub;
    private readonly ComboBox _cmbAdapters;
    private readonly LinkLabel _lnkManualIp;
    private readonly TextBox _txtManualIp;
    private readonly TextBox _txtToken;
    private readonly TextBox _txtBridge;
    private readonly Label _lblInlineWarning;
    private readonly Label _lblHelp;
    private readonly TextBox _txtKey;
    private readonly Button _btnPaste;
    private readonly Button _btnToggleKey;
    private readonly Label _lblValidation;
    private readonly Button _btnCancel;
    private readonly Button _btnSave;

    private bool _useManualIp;
    private bool _keyVisible;
    private bool _saving;
    private string _currentLanIp;
    private string _validatedKey = string.Empty;

    public TraySettings UpdatedSettings { get; private set; }
    public string? VerifiedKeyHint { get; private set; }

    // Palette matching the approved Stitch dark Win11 mockup
    private static readonly Color BgSurface = Color.FromArgb(0x22, 0x1F, 0x1D);
    private static readonly Color BgLow = Color.FromArgb(0x1E, 0x1B, 0x19);
    private static readonly Color BgLowest = Color.FromArgb(0x10, 0x0E, 0x0C);
    private static readonly Color BorderColor = Color.FromArgb(0x51, 0x45, 0x35);
    private static readonly Color TextPrimary = Color.FromArgb(0xE9, 0xE1, 0xDD);
    private static readonly Color TextMuted = Color.FromArgb(0xD6, 0xC4, 0xAF);
    private static readonly Color AccentAmber = Color.FromArgb(0xE5, 0xA0, 0x30);
    private static readonly Color AccentLink = Color.FromArgb(0xFF, 0xBD, 0x5B);
    private static readonly Color AccentTextDark = Color.FromArgb(0x29, 0x18, 0x00);
    private static readonly Color ValidColor = Color.FromArgb(0xFF, 0xBD, 0x5B);
    private static readonly Color ErrorColor = Color.FromArgb(0xFF, 0xB4, 0xAB);

    public PairingDialog(
        IReadOnlyList<LanAdapterInfo> adapters,
        TraySettings currentSettings,
        string settingsPath,
        int port,
        bool isPaired,
        string? currentKeyHint,
        string pairingPath,
        HttpClient http)
    {
        _adapters = adapters;
        _settingsPath = settingsPath;
        _port = port;
        _initialPaired = isPaired;
        _initialKeyHint = currentKeyHint;
        _pairingPath = pairingPath;
        _http = http;

        UpdatedSettings = new TraySettings
        {
            SelectedIp = currentSettings.SelectedIp,
            ManualIp = currentSettings.ManualIp,
            UseManualIp = currentSettings.UseManualIp
        };
        _useManualIp = UpdatedSettings.UseManualIp && LanSelector.IsValidIpv4(UpdatedSettings.ManualIp);
        _currentLanIp = LanSelector.ResolveEffectiveLanIp(_adapters, UpdatedSettings);

        Text = "Parear placa na rede local";
        FormBorderStyle = FormBorderStyle.FixedDialog;
        StartPosition = FormStartPosition.CenterScreen;
        MaximizeBox = false;
        MinimizeBox = false;
        ShowInTaskbar = false;
        AutoScaleMode = AutoScaleMode.Dpi;
        AutoScaleDimensions = new SizeF(96F, 96F);
        AutoSize = true;
        AutoSizeMode = AutoSizeMode.GrowAndShrink;
        BackColor = BgSurface;
        ForeColor = TextPrimary;
        Font = new Font("Segoe UI", 9.5f);

        var monoFont = new Font("Consolas", 9.5f);
        var monoSmallFont = new Font("Consolas", 8.5f);
        var titleFont = new Font("Segoe UI", 12f, FontStyle.Bold);
        var sectionFont = new Font("Segoe UI", 9.5f, FontStyle.Bold);
        var smallFont = new Font("Segoe UI", 8.5f);

        var root = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            ColumnCount = 1,
            RowCount = 5,
            Margin = Padding.Empty,
            Padding = Padding.Empty,
            BackColor = BgSurface
        };
        root.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));

        // 1. Header
        var headerPanel = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            ColumnCount = 1,
            RowCount = 2,
            Padding = new Padding(20, 16, 20, 12),
            Margin = Padding.Empty,
            BackColor = BgLow
        };
        headerPanel.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));

        var lblTitle = new Label
        {
            Text = "Parear placa na rede local",
            Font = titleFont,
            ForeColor = TextPrimary,
            AutoSize = true,
            Margin = new Padding(0, 0, 0, 4)
        };
        _lblSub = new Label
        {
            Font = monoSmallFont,
            ForeColor = TextMuted,
            AutoSize = true,
            Margin = Padding.Empty
        };
        headerPanel.Controls.Add(lblTitle, 0, 0);
        headerPanel.Controls.Add(_lblSub, 0, 1);

        var headerDivider = CreateDivider();

        // 2. Body
        var body = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            ColumnCount = 1,
            Padding = new Padding(20, 16, 20, 16),
            Margin = Padding.Empty,
            BackColor = BgSurface
        };
        body.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));

        int bodyRow = 0;

        // Step 1 title
        var lblStep1 = new Label
        {
            Text = "1. Rede local e endereços do PC",
            Font = sectionFont,
            ForeColor = TextPrimary,
            AutoSize = true,
            Margin = new Padding(0, 0, 0, 10)
        };
        body.Controls.Add(lblStep1, 0, bodyRow++);

        // Adapter label + manual IP link
        var adapterHeader = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            ColumnCount = 2,
            RowCount = 1,
            Margin = new Padding(0, 0, 0, 4),
            Padding = Padding.Empty
        };
        adapterHeader.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        adapterHeader.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));

        var lblAdapter = new Label
        {
            Text = "Adaptador de rede local",
            Font = smallFont,
            ForeColor = TextMuted,
            AutoSize = true,
            Anchor = AnchorStyles.Left | AnchorStyles.Bottom,
            Margin = Padding.Empty
        };
        _lnkManualIp = new LinkLabel
        {
            Text = _useManualIp ? "Usar adaptador detectado" : "Usar IP manual",
            Font = smallFont,
            LinkColor = AccentLink,
            ActiveLinkColor = AccentAmber,
            VisitedLinkColor = AccentLink,
            LinkBehavior = LinkBehavior.HoverUnderline,
            AutoSize = true,
            Anchor = AnchorStyles.Right | AnchorStyles.Bottom,
            Margin = new Padding(12, 0, 0, 0)
        };
        _lnkManualIp.LinkClicked += (_, _) => ToggleManualIpMode();
        adapterHeader.Controls.Add(lblAdapter, 0, 0);
        adapterHeader.Controls.Add(_lnkManualIp, 1, 0);
        body.Controls.Add(adapterHeader, 0, bodyRow++);

        // Adapter dropdown
        _cmbAdapters = new ComboBox
        {
            DropDownStyle = ComboBoxStyle.DropDownList,
            Dock = DockStyle.Fill,
            BackColor = BgLowest,
            ForeColor = TextPrimary,
            FlatStyle = FlatStyle.Flat,
            Font = Font,
            Margin = new Padding(0, 0, 0, 10),
            Visible = !_useManualIp
        };
        PopulateAdapters();
        _cmbAdapters.SelectedIndexChanged += (_, _) => OnAdapterSelectionChanged();
        body.Controls.Add(_cmbAdapters, 0, bodyRow++);

        // Manual IP input (visible only in manual mode)
        _txtManualIp = new TextBox
        {
            Dock = DockStyle.Fill,
            BackColor = BgLowest,
            ForeColor = TextPrimary,
            BorderStyle = BorderStyle.FixedSingle,
            Font = monoFont,
            PlaceholderText = "Ex.: 192.168.1.42",
            Text = UpdatedSettings.ManualIp ?? _currentLanIp,
            Margin = new Padding(0, 0, 0, 10),
            Visible = _useManualIp
        };
        _txtManualIp.TextChanged += (_, _) => OnManualIpChanged();
        body.Controls.Add(_txtManualIp, 0, bodyRow++);

        // Tokenserver URL row
        var lblToken = new Label
        {
            Text = "Tokenserver do PC",
            Font = smallFont,
            ForeColor = TextMuted,
            AutoSize = true,
            Margin = new Padding(0, 0, 0, 4)
        };
        body.Controls.Add(lblToken, 0, bodyRow++);

        _txtToken = CreateReadOnlyUrlBox(monoFont);
        var btnCopyToken = CreateSecondaryButton("Copiar");
        btnCopyToken.Click += (_, _) => CopyWithFeedback(_txtToken.Text, btnCopyToken, "Copiar");
        body.Controls.Add(CreateInputActionRow(_txtToken, btnCopyToken), 0, bodyRow++);

        // Bridge URL row
        var lblBridge = new Label
        {
            Text = "Ponte Lumen do PC",
            Font = smallFont,
            ForeColor = TextMuted,
            AutoSize = true,
            Margin = new Padding(0, 8, 0, 4)
        };
        body.Controls.Add(lblBridge, 0, bodyRow++);

        _txtBridge = CreateReadOnlyUrlBox(monoFont);
        var btnCopyBridge = CreateSecondaryButton("Copiar");
        btnCopyBridge.Click += (_, _) => CopyWithFeedback(_txtBridge.Text, btnCopyBridge, "Copiar");
        body.Controls.Add(CreateInputActionRow(_txtBridge, btnCopyBridge), 0, bodyRow++);

        // Copy both URLs button
        var btnCopyBoth = CreateSecondaryButton("Copiar ambas as URLs");
        btnCopyBoth.Margin = new Padding(0, 10, 0, 4);
        btnCopyBoth.Anchor = AnchorStyles.Left;
        btnCopyBoth.Click += (_, _) =>
        {
            var (_, _, combined) = PairingHelpers.FormatLanUrls(_currentLanIp, _port);
            CopyWithFeedback(combined, btnCopyBoth, "Copiar ambas as URLs");
        };
        body.Controls.Add(btnCopyBoth, 0, bodyRow++);

        // Inline warning label (clipboard errors, manual IP errors, verification warnings)
        _lblInlineWarning = new Label
        {
            Font = smallFont,
            ForeColor = ErrorColor,
            AutoSize = true,
            Visible = false,
            Margin = new Padding(0, 4, 0, 4)
        };
        body.Controls.Add(_lblInlineWarning, 0, bodyRow++);

        // Mid divider
        var midDivider = CreateDivider();
        midDivider.Margin = new Padding(0, 10, 0, 12);
        body.Controls.Add(midDivider, 0, bodyRow++);

        // Step 2 title & help
        var lblStep2 = new Label
        {
            Text = "2. Chave de pareamento da placa",
            Font = sectionFont,
            ForeColor = TextPrimary,
            AutoSize = true,
            Margin = new Padding(0, 0, 0, 4)
        };
        body.Controls.Add(lblStep2, 0, bodyRow++);

        _lblHelp = new Label
        {
            Text = "Copie a chave exibida na tela de pareamento da placa (64 caracteres hex ou JSON do QR).",
            Font = smallFont,
            ForeColor = TextMuted,
            AutoSize = true,
            Margin = new Padding(0, 0, 0, 8)
        };
        body.Controls.Add(_lblHelp, 0, bodyRow++);

        // Key input + Colar + Mostrar
        _txtKey = new TextBox
        {
            Dock = DockStyle.Fill,
            BackColor = BgLowest,
            ForeColor = TextPrimary,
            BorderStyle = BorderStyle.FixedSingle,
            Font = monoFont,
            PasswordChar = '•',
            MaxLength = 1024,
            PlaceholderText = "Cole a chave de 64 caracteres ou o JSON do QR",
            Margin = new Padding(0, 2, 8, 2)
        };
        _txtKey.TextChanged += (_, _) => ValidateInput();

        _btnPaste = CreateSecondaryButton("Colar");
        _btnPaste.Margin = new Padding(0, 0, 6, 0);
        _btnPaste.Click += (_, _) => PasteKeyFromClipboard();

        _btnToggleKey = CreateSecondaryButton("Mostrar");
        _btnToggleKey.Margin = Padding.Empty;
        _btnToggleKey.Click += (_, _) => ToggleKeyVisibility();

        var keyRow = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            ColumnCount = 3,
            RowCount = 1,
            Margin = new Padding(0, 0, 0, 6),
            Padding = Padding.Empty
        };
        keyRow.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        keyRow.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        keyRow.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        keyRow.Controls.Add(_txtKey, 0, 0);
        keyRow.Controls.Add(_btnPaste, 1, 0);
        keyRow.Controls.Add(_btnToggleKey, 2, 0);
        body.Controls.Add(keyRow, 0, bodyRow++);

        // Live validation & non-secret fingerprint line
        _lblValidation = new Label
        {
            Text = "Cole a chave hexadecimal de 64 caracteres ou o JSON do QR.",
            Font = smallFont,
            ForeColor = TextMuted,
            AutoSize = true,
            Margin = new Padding(0, 2, 0, 0)
        };
        body.Controls.Add(_lblValidation, 0, bodyRow++);

        // 3. Footer
        var footerDivider = CreateDivider();
        var footerPanel = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            ColumnCount = 2,
            RowCount = 1,
            Padding = new Padding(20, 12, 20, 12),
            Margin = Padding.Empty,
            BackColor = BgLow
        };
        footerPanel.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50F));
        footerPanel.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50F));

        _btnCancel = CreateSecondaryButton("Cancelar");
        _btnCancel.Anchor = AnchorStyles.Left;
        _btnCancel.DialogResult = DialogResult.Cancel;

        _btnSave = new Button
        {
            Text = "Salvar e verificar",
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            Padding = new Padding(14, 5, 14, 5),
            FlatStyle = FlatStyle.Flat,
            BackColor = AccentAmber,
            ForeColor = AccentTextDark,
            Font = sectionFont,
            Enabled = false,
            Cursor = Cursors.Hand,
            Anchor = AnchorStyles.Right,
            Margin = Padding.Empty
        };
        _btnSave.FlatAppearance.BorderSize = 0;
        _btnSave.Click += async (_, _) => await SaveKeyAsync();

        footerPanel.Controls.Add(_btnCancel, 0, 0);
        footerPanel.Controls.Add(_btnSave, 1, 0);

        root.Controls.Add(headerPanel, 0, 0);
        root.Controls.Add(headerDivider, 0, 1);
        root.Controls.Add(body, 0, 2);
        root.Controls.Add(footerDivider, 0, 3);
        root.Controls.Add(footerPanel, 0, 4);

        Controls.Add(root);

        ApplyDpiWrappingWidths();
        RefreshLanUrlsDisplay();
        UpdateSaveButtonEnabled();

        CancelButton = _btnCancel;
        AcceptButton = _btnSave;
    }

    protected override void OnDpiChanged(DpiChangedEventArgs e)
    {
        base.OnDpiChanged(e);
        ApplyDpiWrappingWidths();
    }

    private void ApplyDpiWrappingWidths()
    {
        int contentWidth = LogicalToDeviceUnits(520);
        MinimumSize = new Size(LogicalToDeviceUnits(560), 0);
        _lblHelp.MaximumSize = new Size(contentWidth, 0);
        _lblValidation.MaximumSize = new Size(contentWidth, 0);
        _lblInlineWarning.MaximumSize = new Size(contentWidth, 0);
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

    private void ToggleManualIpMode()
    {
        _useManualIp = !_useManualIp;
        _cmbAdapters.Visible = !_useManualIp;
        _txtManualIp.Visible = _useManualIp;
        _lnkManualIp.Text = _useManualIp ? "Usar adaptador detectado" : "Usar IP manual";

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
            ClearInlineWarning();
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
            RefreshLanUrlsDisplay();
            UpdateSaveButtonEnabled();
        }
    }

    private void OnManualIpChanged()
    {
        if (!_useManualIp) return;
        string candidate = _txtManualIp.Text.Trim();
        if (LanSelector.IsValidIpv4(candidate))
        {
            _currentLanIp = candidate;
            UpdatedSettings.UseManualIp = true;
            UpdatedSettings.ManualIp = candidate;
            PersistSettingsQuietly();
            ClearInlineWarning();
            RefreshLanUrlsDisplay();
        }
        else
        {
            ShowInlineWarning("Informe um endereço IPv4 válido da sua rede local (ex.: 192.168.1.42).");
        }
        UpdateSaveButtonEnabled();
    }

    private void PersistSettingsQuietly()
    {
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
        _txtToken.Text = tokenUrl;
        _txtBridge.Text = bridgeUrl;

        string statusPart = _initialPaired
            ? (!string.IsNullOrWhiteSpace(_initialKeyHint)
                ? $"Pareamento ativo ({_initialKeyHint})"
                : "Pareamento configurado")
            : "Pronto para verificar";
        _lblSub.Text = $"● LAN {_currentLanIp}:{_port} · {statusPart}";
    }

    private static Panel CreateDivider() => new()
    {
        Dock = DockStyle.Fill,
        Height = 1,
        Margin = Padding.Empty,
        BackColor = BorderColor
    };

    private static TextBox CreateReadOnlyUrlBox(Font font) => new()
    {
        ReadOnly = true,
        Dock = DockStyle.Fill,
        BackColor = BgLowest,
        ForeColor = TextPrimary,
        BorderStyle = BorderStyle.FixedSingle,
        Font = font,
        Margin = new Padding(0, 2, 8, 2)
    };

    private static Button CreateSecondaryButton(string text)
    {
        var btn = new Button
        {
            Text = text,
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            Padding = new Padding(10, 4, 10, 4),
            FlatStyle = FlatStyle.Flat,
            BackColor = BgLow,
            ForeColor = TextPrimary,
            Cursor = Cursors.Hand,
            Margin = Padding.Empty
        };
        btn.FlatAppearance.BorderColor = BorderColor;
        btn.FlatAppearance.BorderSize = 1;
        return btn;
    }

    private static TableLayoutPanel CreateInputActionRow(Control input, Button actionButton)
    {
        var row = new TableLayoutPanel
        {
            Dock = DockStyle.Fill,
            AutoSize = true,
            AutoSizeMode = AutoSizeMode.GrowAndShrink,
            ColumnCount = 2,
            RowCount = 1,
            Margin = Padding.Empty,
            Padding = Padding.Empty
        };
        row.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        row.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        row.Controls.Add(input, 0, 0);
        row.Controls.Add(actionButton, 1, 0);
        return row;
    }

    private void ShowInlineWarning(string message)
    {
        _lblInlineWarning.Text = message;
        _lblInlineWarning.ForeColor = ErrorColor;
        _lblInlineWarning.Visible = true;
    }

    private void ClearInlineWarning()
    {
        _lblInlineWarning.Text = string.Empty;
        _lblInlineWarning.Visible = false;
    }

    private void CopyWithFeedback(string text, Button button, string originalLabel)
    {
        try
        {
            Clipboard.SetText(text);
            ClearInlineWarning();
            button.Text = "Copiado";
            button.ForeColor = AccentLink;
            var timer = new System.Windows.Forms.Timer { Interval = 1300 };
            timer.Tick += (_, _) =>
            {
                timer.Stop();
                timer.Dispose();
                if (!button.IsDisposed)
                {
                    button.Text = originalLabel;
                    button.ForeColor = TextPrimary;
                }
            };
            timer.Start();
        }
        catch
        {
            ShowInlineWarning("Não foi possível copiar: a área de transferência do Windows está ocupada. Selecione o endereço e use Ctrl+C.");
        }
    }

    private void PasteKeyFromClipboard()
    {
        try
        {
            if (!Clipboard.ContainsText())
            {
                ShowInlineWarning("A área de transferência não contém texto para colar.");
                return;
            }
            string text = Clipboard.GetText();
            if (string.IsNullOrWhiteSpace(text))
            {
                ShowInlineWarning("A área de transferência está vazia.");
                return;
            }
            ClearInlineWarning();
            _txtKey.Text = text.Trim();
        }
        catch
        {
            ShowInlineWarning("Não foi possível ler a área de transferência do Windows. Use Ctrl+V diretamente no campo da chave.");
        }
    }

    private void ToggleKeyVisibility()
    {
        _keyVisible = !_keyVisible;
        _txtKey.PasswordChar = _keyVisible ? '\0' : '•';
        _btnToggleKey.Text = _keyVisible ? "Ocultar" : "Mostrar";
    }

    private void ValidateInput()
    {
        string raw = _txtKey.Text;
        if (string.IsNullOrWhiteSpace(raw))
        {
            _validatedKey = string.Empty;
            _lblValidation.Text = "Cole a chave hexadecimal de 64 caracteres ou o JSON do QR.";
            _lblValidation.ForeColor = TextMuted;
            UpdateSaveButtonEnabled();
            return;
        }

        if (PairingHelpers.TryExtractPairingKey(raw, out string hexKey))
        {
            _validatedKey = hexKey;
            string hint = PairingHelpers.FormatKeyHint(hexKey);
            _lblValidation.Text = $"● Formato válido · Chave {hint} (compare com a tela da placa)";
            _lblValidation.ForeColor = ValidColor;
        }
        else
        {
            _validatedKey = string.Empty;
            _lblValidation.Text = "Formato inválido · informe 64 caracteres hex ou o JSON do QR.";
            _lblValidation.ForeColor = ErrorColor;
        }
        UpdateSaveButtonEnabled();
    }

    private void UpdateSaveButtonEnabled()
    {
        bool manualIpValid = !_useManualIp || LanSelector.IsValidIpv4(_txtManualIp.Text);
        _btnSave.Enabled = !_saving && !string.IsNullOrEmpty(_validatedKey) && manualIpValid;
    }

    private async Task SaveKeyAsync()
    {
        if (_saving || string.IsNullOrEmpty(_validatedKey))
        {
            return;
        }

        _saving = true;
        UpdateSaveButtonEnabled();
        _btnSave.Text = "Verificando...";
        _btnCancel.Enabled = false;
        ClearInlineWarning();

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
            _btnSave.Text = "Salvar e verificar";
            _btnCancel.Enabled = true;
            UpdateSaveButtonEnabled();
            ShowInlineWarning("Não foi possível salvar o arquivo pairing.json. Verifique as permissões da pasta de dados.");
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
            _btnSave.Text = "Salvar e verificar";
            _btnCancel.Enabled = true;
            UpdateSaveButtonEnabled();
            ShowInlineWarning($"Chave {expectedHint} salva em disco, mas o servidor local não respondeu em 127.0.0.1:{_port}. Verifique se o servidor está ativo e tente novamente.");
            return;
        }

        if (!localPing.Configured || !string.Equals(localPing.KeyHint, expectedHint, StringComparison.OrdinalIgnoreCase))
        {
            _saving = false;
            _btnSave.Text = "Salvar e verificar";
            _btnCancel.Enabled = true;
            UpdateSaveButtonEnabled();
            string loadedInfo = string.IsNullOrWhiteSpace(localPing.KeyHint) ? "nenhuma chave carregada" : $"chave ativa {localPing.KeyHint}";
            ShowInlineWarning($"Chave {expectedHint} salva, mas o servidor reportou {loadedInfo}. Reinicie o servidor ou verifique variáveis de ambiente.");
            return;
        }

        // 2. Testar acessibilidade local no IP LAN selecionado
        if (!string.Equals(_currentLanIp, "127.0.0.1", StringComparison.Ordinal))
        {
            var lanPing = await TryFetchPingAsync($"http://{_currentLanIp}:{_port}/api/ping", TimeSpan.FromSeconds(2.5));
            if (lanPing is null || !lanPing.Ok || !string.Equals(lanPing.KeyHint, expectedHint, StringComparison.OrdinalIgnoreCase))
            {
                _saving = false;
                _btnSave.Text = "Salvar e verificar";
                _btnCancel.Enabled = true;
                UpdateSaveButtonEnabled();
                ShowInlineWarning($"Chave {expectedHint} ativa no PC, mas {_currentLanIp}:{_port} não respondeu na rede local. Escolha outro adaptador ou verifique o Firewall do Windows.");
                return;
            }
        }

        VerifiedKeyHint = expectedHint;
        DialogResult = DialogResult.OK;
        Close();
    }

    private async Task<PingPairingStatus?> TryFetchPingAsync(string url, TimeSpan timeout)
    {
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
}
