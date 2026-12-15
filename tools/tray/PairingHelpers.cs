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
}
