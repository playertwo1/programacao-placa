using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace ProgramacaoPlacaTray;

internal sealed record LanInterfaceSnapshot(
    string Id,
    string Name,
    string Description,
    NetworkInterfaceType InterfaceType,
    OperationalStatus OperationalStatus,
    IReadOnlyList<string> IPv4Addresses,
    bool HasDefaultGateway);

internal sealed record LanAdapterInfo(
    string Id,
    string Name,
    string Description,
    string IpAddress,
    bool HasDefaultGateway,
    bool IsVirtual,
    int Score,
    bool IsRecommended)
{
    public string DisplayLabel
    {
        get
        {
            string baseLabel = $"{Name} · {IpAddress}";
            if (IsRecommended)
            {
                return $"{baseLabel} (Recomendado)";
            }
            if (IsVirtual)
            {
                return $"{baseLabel} (Virtual)";
            }
            return baseLabel;
        }
    }

    public override string ToString() => DisplayLabel;
}

internal sealed class TraySettings
{
    [JsonPropertyName("selected_ip")]
    public string? SelectedIp { get; set; }

    [JsonPropertyName("manual_ip")]
    public string? ManualIp { get; set; }

    [JsonPropertyName("use_manual_ip")]
    public bool UseManualIp { get; set; }
}

internal static class TraySettingsStore
{
    private static readonly JsonSerializerOptions JsonOptions = new()
    {
        WriteIndented = true
    };

    public static TraySettings Load(string path)
    {
        try
        {
            if (!File.Exists(path))
            {
                return new TraySettings();
            }
            string json = File.ReadAllText(path, Encoding.UTF8);
            return JsonSerializer.Deserialize<TraySettings>(json) ?? new TraySettings();
        }
        catch
        {
            return new TraySettings();
        }
    }

    public static void SaveAtomic(string path, TraySettings settings)
    {
        string? dir = Path.GetDirectoryName(path);
        if (!string.IsNullOrEmpty(dir))
        {
            Directory.CreateDirectory(dir);
        }
        string json = JsonSerializer.Serialize(settings, JsonOptions);
        string tempPath = path + ".tmp";
        File.WriteAllText(tempPath, json, new UTF8Encoding(encoderShouldEmitUTF8Identifier: false));
        File.Move(tempPath, path, overwrite: true);
    }
}

internal static class LanSelector
{
    private static readonly string[] VirtualKeywords =
    {
        "wsl",
        "hyper-v",
        "vethernet",
        "docker",
        "virtualbox",
        "vbox",
        "vmware",
        "vmnet",
        "tap-",
        "tap ",
        "wintun",
        "tun",
        "vpn",
        "wireguard",
        "tailscale",
        "zerotier",
        "openvpn",
        "nordlynx",
        "hamachi",
        "radmin",
        "loopback",
        "teredo",
        "isatap",
        "npcap",
        "bluetooth",
        "virtual",
        "container",
        "bridge"
    };

    public static bool IsValidIpv4(string? value)
    {
        if (string.IsNullOrWhiteSpace(value))
        {
            return false;
        }
        string trimmed = value.Trim();
        if (!IPAddress.TryParse(trimmed, out var ip) || ip.AddressFamily != AddressFamily.InterNetwork)
        {
            return false;
        }
        // Require canonical 4-octet dotted-quad representation.
        if (!string.Equals(ip.ToString(), trimmed, StringComparison.Ordinal))
        {
            return false;
        }
        byte[] bytes = ip.GetAddressBytes();
        if (bytes[0] == 0 || bytes[0] == 127 || bytes[0] >= 224)
        {
            return false;
        }
        if (bytes[0] == 169 && bytes[1] == 254)
        {
            return false;
        }
        return true;
    }

    public static bool IsVirtualAdapter(string? name, string? description, NetworkInterfaceType interfaceType)
    {
        if (interfaceType is NetworkInterfaceType.Loopback or NetworkInterfaceType.Tunnel)
        {
            return true;
        }

        string combined = $"{name ?? string.Empty} {description ?? string.Empty}".ToLowerInvariant();
        foreach (string keyword in VirtualKeywords)
        {
            if (combined.Contains(keyword, StringComparison.Ordinal))
            {
                return true;
            }
        }
        return false;
    }

    public static IReadOnlyList<LanAdapterInfo> RankAdapters(IEnumerable<LanInterfaceSnapshot> snapshots)
    {
        var raw = new List<LanAdapterInfo>();
        var seenIps = new HashSet<string>(StringComparer.Ordinal);

        foreach (var snap in snapshots)
        {
            if (snap.OperationalStatus != OperationalStatus.Up)
            {
                continue;
            }
            if (snap.InterfaceType is NetworkInterfaceType.Loopback or NetworkInterfaceType.Tunnel)
            {
                continue;
            }

            bool isVirtual = IsVirtualAdapter(snap.Name, snap.Description, snap.InterfaceType);

            foreach (string candidateIp in snap.IPv4Addresses)
            {
                if (!IsValidIpv4(candidateIp))
                {
                    continue;
                }
                string ip = candidateIp.Trim();
                if (!seenIps.Add(ip))
                {
                    continue;
                }

                int score = ComputeScore(ip, snap.InterfaceType, snap.HasDefaultGateway, isVirtual);
                raw.Add(new LanAdapterInfo(
                    snap.Id,
                    string.IsNullOrWhiteSpace(snap.Name) ? ip : snap.Name.Trim(),
                    snap.Description ?? string.Empty,
                    ip,
                    snap.HasDefaultGateway,
                    isVirtual,
                    score,
                    IsRecommended: false));
            }
        }

        var ordered = raw
            .OrderByDescending(a => a.Score)
            .ThenBy(a => a.IsVirtual)
            .ThenBy(a => a.Name, StringComparer.OrdinalIgnoreCase)
            .ThenBy(a => a.IpAddress, StringComparer.Ordinal)
            .ToList();

        if (ordered.Count > 0)
        {
            ordered[0] = ordered[0] with { IsRecommended = true };
        }

        return ordered;
    }

    public static string ResolveEffectiveLanIp(IReadOnlyList<LanAdapterInfo> rankedAdapters, TraySettings? settings)
    {
        if (settings is not null)
        {
            if (settings.UseManualIp && IsValidIpv4(settings.ManualIp))
            {
                return settings.ManualIp!.Trim();
            }

            if (!string.IsNullOrWhiteSpace(settings.SelectedIp))
            {
                var matched = rankedAdapters.FirstOrDefault(
                    a => string.Equals(a.IpAddress, settings.SelectedIp.Trim(), StringComparison.Ordinal));
                if (matched is not null)
                {
                    return matched.IpAddress;
                }
            }
        }

        return rankedAdapters.Count > 0 ? rankedAdapters[0].IpAddress : "127.0.0.1";
    }

    private static int ComputeScore(string ip, NetworkInterfaceType interfaceType, bool hasDefaultGateway, bool isVirtual)
    {
        int score = 0;

        if (hasDefaultGateway)
        {
            score += 1000;
        }

        if (isVirtual)
        {
            score -= 2000;
        }
        else if (interfaceType is NetworkInterfaceType.Wireless80211
            or NetworkInterfaceType.Ethernet
            or NetworkInterfaceType.GigabitEthernet
            or NetworkInterfaceType.FastEthernetT
            or NetworkInterfaceType.FastEthernetFx)
        {
            score += 300;
        }

        if (IPAddress.TryParse(ip, out var parsed))
        {
            byte[] b = parsed.GetAddressBytes();
            if (b[0] == 192 && b[1] == 168)
            {
                score += 200;
            }
            else if (b[0] == 10)
            {
                score += 150;
            }
            else if (b[0] == 172 && b[1] >= 16 && b[1] <= 31)
            {
                score += 140;
            }
            else if (b[0] == 100 && b[1] >= 64 && b[1] <= 127)
            {
                // CGNAT / Tailscale overlay range
                score -= 400;
            }
        }

        return score;
    }
}

internal sealed record PingPairingStatus(
    bool Ok,
    string Service,
    bool Configured,
    string? KeyHint,
    bool OpenUsageConnected,
    int OpenUsageAccounts,
    string? OpenUsageError,
    string Source = "none",
    string[]? ShadowedSources = null);

internal sealed record PortOwnerInfo(int Pid, string ProcessName)
{
    public string DisplayText => string.IsNullOrWhiteSpace(ProcessName)
        ? $"PID {Pid}"
        : $"{ProcessName} (PID {Pid})";
}

internal enum WatchdogDecision
{
    Wait,
    RestartNow,
    PausedForPortConflict
}

internal sealed class WatchdogBackoff
{
    private readonly int _maxConflictRetries;
    private readonly TimeSpan _baseConflictDelay;
    private readonly TimeSpan _maxConflictDelay;
    private readonly TimeSpan _standardRestartCooldown;

    private int _conflictRetries;
    private DateTime _nextAllowedUtc = DateTime.MinValue;

    public WatchdogBackoff(
        int maxConflictRetries = 3,
        TimeSpan? baseConflictDelay = null,
        TimeSpan? maxConflictDelay = null,
        TimeSpan? standardRestartCooldown = null)
    {
        _maxConflictRetries = Math.Max(1, maxConflictRetries);
        _baseConflictDelay = baseConflictDelay ?? TimeSpan.FromSeconds(15);
        _maxConflictDelay = maxConflictDelay ?? TimeSpan.FromSeconds(120);
        _standardRestartCooldown = standardRestartCooldown ?? TimeSpan.FromSeconds(10);
    }

    public int ConflictRetries => _conflictRetries;
    public bool PausedDueToPortConflict => _conflictRetries >= _maxConflictRetries;
    public DateTime NextAllowedUtc => _nextAllowedUtc;

    public void Reset()
    {
        _conflictRetries = 0;
        _nextAllowedUtc = DateTime.MinValue;
    }

    public WatchdogDecision Evaluate(DateTime nowUtc, bool hasPortConflict)
    {
        if (hasPortConflict)
        {
            if (_conflictRetries >= _maxConflictRetries)
            {
                return WatchdogDecision.PausedForPortConflict;
            }
            if (nowUtc < _nextAllowedUtc)
            {
                return WatchdogDecision.Wait;
            }

            int shift = Math.Min(_conflictRetries, 6);
            double seconds = Math.Min(_baseConflictDelay.TotalSeconds * (1 << shift), _maxConflictDelay.TotalSeconds);
            _conflictRetries++;
            _nextAllowedUtc = nowUtc.AddSeconds(seconds);
            return WatchdogDecision.RestartNow;
        }

        // No port conflict: clear conflict counter and use standard cooldown.
        _conflictRetries = 0;
        if (nowUtc < _nextAllowedUtc)
        {
            return WatchdogDecision.Wait;
        }
        _nextAllowedUtc = nowUtc.Add(_standardRestartCooldown);
        return WatchdogDecision.RestartNow;
    }

    public static string FormatConflictStatus(int port, PortOwnerInfo? owner, bool paused)
    {
        string holder = owner is not null ? owner.DisplayText : "outro processo";
        return paused
            ? $"Conflito na porta {port} · {holder} (reinício pausado)"
            : $"Conflito na porta {port} · {holder}";
    }
}
