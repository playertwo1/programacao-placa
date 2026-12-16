using System.Text;
using System.Text.Json;

namespace ProgramacaoPlacaTray;

internal enum PairingValidationState
{
    Empty,
    Valid,
    Invalid
}

internal readonly record struct PairingValidationResult(
    PairingValidationState State,
    string ValidatedKey,
    string Message)
{
    public bool CanSave => State == PairingValidationState.Valid && !string.IsNullOrEmpty(ValidatedKey);
}

internal static class PairingHelpers
{
    public const string EmptyKeyHint = "Cole a chave hexadecimal de 64 caracteres ou o JSON do QR";
    public const string ValidKeyMessage = "Formato válido · pronto para salvar";
    public const string InvalidKeyMessage = "Formato inválido · informe 64 caracteres hex ou o JSON do QR";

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

    public static PairingValidationResult EvaluatePairingInput(string? rawInput)
    {
        if (string.IsNullOrWhiteSpace(rawInput))
        {
            return new PairingValidationResult(
                PairingValidationState.Empty,
                string.Empty,
                EmptyKeyHint);
        }

        if (TryExtractPairingKey(rawInput, out string hexKey))
        {
            return new PairingValidationResult(
                PairingValidationState.Valid,
                hexKey,
                ValidKeyMessage);
        }

        return new PairingValidationResult(
            PairingValidationState.Invalid,
            string.Empty,
            InvalidKeyMessage);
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

    public static string FormatKeyHint(string? hexKey)
    {
        if (string.IsNullOrWhiteSpace(hexKey))
        {
            return string.Empty;
        }
        string trimmed = hexKey.Trim().ToLowerInvariant();
        if (trimmed.Length < 8)
        {
            return string.Empty;
        }
        return $"{trimmed[..4]}...{trimmed[^4..]}";
    }

    public static PingPairingStatus? TryParsePingStatus(string? pingJson, bool fallbackPairingConfigured = false)
    {
        if (string.IsNullOrWhiteSpace(pingJson))
        {
            return null;
        }
        try
        {
            using var doc = JsonDocument.Parse(pingJson);
            if (doc.RootElement.ValueKind != JsonValueKind.Object)
            {
                return null;
            }
            var root = doc.RootElement;
            bool ok = root.TryGetProperty("ok", out var okEl) && okEl.ValueKind == JsonValueKind.True;
            string service = root.TryGetProperty("service", out var svcEl) && svcEl.ValueKind == JsonValueKind.String
                ? svcEl.GetString() ?? string.Empty
                : string.Empty;

            var (configured, source, shadowed) = ParsePairingPingStatus(root, fallbackPairingConfigured);
            string? keyHint = null;
            if (root.TryGetProperty("pairing", out var pairingEl) &&
                pairingEl.ValueKind == JsonValueKind.Object &&
                pairingEl.TryGetProperty("key_hint", out var hintEl) &&
                hintEl.ValueKind == JsonValueKind.String)
            {
                string? rawHint = hintEl.GetString();
                if (!string.IsNullOrWhiteSpace(rawHint))
                {
                    keyHint = rawHint.Trim();
                }
            }

            bool ouConnected = false;
            int ouAccounts = 0;
            string? ouError = null;
            if (root.TryGetProperty("openusage", out var ou) && ou.ValueKind == JsonValueKind.Object)
            {
                ouConnected = ou.TryGetProperty("connected", out var c) && c.ValueKind == JsonValueKind.True;
                ouAccounts = ou.TryGetProperty("accounts", out var a) && a.TryGetInt32(out var n) ? n : 0;
                if (ou.TryGetProperty("error", out var err) && err.ValueKind == JsonValueKind.String)
                {
                    ouError = err.GetString();
                }
            }

            return new PingPairingStatus(ok, service, configured, keyHint, ouConnected, ouAccounts, ouError, source, shadowed);
        }
        catch (JsonException)
        {
            return null;
        }
    }
}
