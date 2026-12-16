using System.Text;
using System.Text.Json;
using Xunit;

namespace ProgramacaoPlacaTray.Tests;

public sealed class PairingHelpersTests
{
    private const string ValidHexLower = "a4f9c2e81b7d30549e6a1f8c2d4b7e90a1c3f5e7890b2d4f6a8c0e2b4d6f8a1c";
    private const string ValidHexUpper = "A4F9C2E81B7D30549E6A1F8C2D4B7E90A1C3F5E7890B2D4F6A8C0E2B4D6F8A1C";

    [Fact]
    public void FormatLanUrls_WithValidIp_FormatsBothUrlsAndCombinedText()
    {
        var (tokenUrl, bridgeUrl, combined) = PairingHelpers.FormatLanUrls("192.168.1.42", 8737);

        Assert.Equal("http://192.168.1.42:8737/api/tokens", tokenUrl);
        Assert.Equal("http://192.168.1.42:8737", bridgeUrl);
        Assert.Equal("http://192.168.1.42:8737/api/tokens\r\nhttp://192.168.1.42:8737", combined);
    }

    [Theory]
    [InlineData("")]
    [InlineData("   ")]
    public void FormatLanUrls_WithBlankIp_FallsBackToLoopback(string blankIp)
    {
        var (tokenUrl, bridgeUrl, combined) = PairingHelpers.FormatLanUrls(blankIp, 8737);

        Assert.Equal("http://127.0.0.1:8737/api/tokens", tokenUrl);
        Assert.Equal("http://127.0.0.1:8737", bridgeUrl);
        Assert.Equal("http://127.0.0.1:8737/api/tokens\r\nhttp://127.0.0.1:8737", combined);
    }

    [Fact]
    public void FormatLanUrls_TrimsSurroundingWhitespace()
    {
        var (tokenUrl, bridgeUrl, _) = PairingHelpers.FormatLanUrls("  10.0.0.15 \t ", 9000);

        Assert.Equal("http://10.0.0.15:9000/api/tokens", tokenUrl);
        Assert.Equal("http://10.0.0.15:9000", bridgeUrl);
    }

    [Theory]
    [InlineData(ValidHexLower, true)]
    [InlineData(ValidHexUpper, true)]
    [InlineData("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef", true)]
    [InlineData(null, false)]
    [InlineData("", false)]
    [InlineData("short", false)]
    [InlineData("a4f9c2e81b7d30549e6a1f8c2d4b7e90a1c3f5e7890b2d4f6a8c0e2b4d6f8a1", false)]   // 63 chars
    [InlineData("a4f9c2e81b7d30549e6a1f8c2d4b7e90a1c3f5e7890b2d4f6a8c0e2b4d6f8a1c0", false)] // 65 chars
    [InlineData("g4f9c2e81b7d30549e6a1f8c2d4b7e90a1c3f5e7890b2d4f6a8c0e2b4d6f8a1c", false)]  // non-hex 'g'
    public void IsValidHexKey_ValidatesLengthAndHexAlphabet(string? candidate, bool expected)
    {
        Assert.Equal(expected, PairingHelpers.IsValidHexKey(candidate));
    }

    [Fact]
    public void TryExtractPairingKey_AcceptsRawHexAndNormalizesToLowercase()
    {
        bool ok = PairingHelpers.TryExtractPairingKey($"  {ValidHexUpper}\r\n", out string extracted);

        Assert.True(ok);
        Assert.Equal(ValidHexLower, extracted);
    }

    [Theory]
    [InlineData("k")]
    [InlineData("pairing_key")]
    [InlineData("key")]
    public void TryExtractPairingKey_AcceptsQrJsonFields(string fieldName)
    {
        string json = $"{{\"{fieldName}\": \" {ValidHexUpper} \", \"v\": 1}}";

        bool ok = PairingHelpers.TryExtractPairingKey(json, out string extracted);

        Assert.True(ok);
        Assert.Equal(ValidHexLower, extracted);
    }

    [Theory]
    [InlineData(null)]
    [InlineData("")]
    [InlineData("   ")]
    [InlineData("not-a-valid-key")]
    [InlineData("{invalid json")]
    [InlineData("{\"k\": \"too-short\"}")]
    [InlineData("{\"other\": \"a4f9c2e81b7d30549e6a1f8c2d4b7e90a1c3f5e7890b2d4f6a8c0e2b4d6f8a1c\"}")]
    [InlineData("{\"k\": 12345}")]
    public void TryExtractPairingKey_RejectsInvalidInputs(string? input)
    {
        bool ok = PairingHelpers.TryExtractPairingKey(input, out string extracted);

        Assert.False(ok);
        Assert.Equal(string.Empty, extracted);
    }

    [Fact]
    public void EvaluatePairingInput_ReturnsExpectedStates()
    {
        var empty = PairingHelpers.EvaluatePairingInput("   ");
        Assert.Equal(PairingValidationState.Empty, empty.State);
        Assert.False(empty.CanSave);
        Assert.Equal(PairingHelpers.EmptyKeyHint, empty.Message);

        var invalid = PairingHelpers.EvaluatePairingInput("abc123");
        Assert.Equal(PairingValidationState.Invalid, invalid.State);
        Assert.False(invalid.CanSave);
        Assert.Equal(PairingHelpers.InvalidKeyMessage, invalid.Message);

        var valid = PairingHelpers.EvaluatePairingInput($"{{\"k\":\"{ValidHexUpper}\"}}");
        Assert.Equal(PairingValidationState.Valid, valid.State);
        Assert.True(valid.CanSave);
        Assert.Equal(ValidHexLower, valid.ValidatedKey);
        Assert.Equal(PairingHelpers.ValidKeyMessage, valid.Message);
    }

    [Fact]
    public void SavePairingKeyAtomic_WritesLowercaseUtf8WithoutBomAndCleansTempFile()
    {
        string tempDir = Path.Combine(Path.GetTempPath(), "pairing-tests-" + Guid.NewGuid().ToString("N"));
        string targetPath = Path.Combine(tempDir, "nested", "pairing.json");
        try
        {
            PairingHelpers.SavePairingKeyAtomic(targetPath, ValidHexUpper);

            Assert.True(File.Exists(targetPath));
            Assert.False(File.Exists(targetPath + ".tmp"));

            byte[] rawBytes = File.ReadAllBytes(targetPath);
            // Must not start with UTF-8 BOM (EF BB BF).
            Assert.False(rawBytes.Length >= 3 && rawBytes[0] == 0xEF && rawBytes[1] == 0xBB && rawBytes[2] == 0xBF);

            string content = Encoding.UTF8.GetString(rawBytes);
            using var doc = JsonDocument.Parse(content);
            Assert.Equal(ValidHexLower, doc.RootElement.GetProperty("k").GetString());
        }
        finally
        {
            if (Directory.Exists(tempDir))
            {
                Directory.Delete(tempDir, recursive: true);
            }
        }
    }

    [Fact]
    public void SavePairingKeyAtomic_ThrowsOnInvalidKey()
    {
        string targetPath = Path.Combine(Path.GetTempPath(), "pairing-invalid-" + Guid.NewGuid().ToString("N"), "pairing.json");

        Assert.Throws<ArgumentException>(() => PairingHelpers.SavePairingKeyAtomic(targetPath, "invalid-key"));
        Assert.False(File.Exists(targetPath));
    }

    [Theory]
    [InlineData(true, 3, null, "OpenUsage: conectado (3 contas)")]
    [InlineData(false, 0, "not_checked", "OpenUsage: verificando...")]
    [InlineData(false, 0, "not_paired", "OpenUsage: não pareado (fallback ativo)")]
    [InlineData(false, 0, "http_401", "OpenUsage: token inválido (HTTP 401)")]
    [InlineData(false, 0, "bridge_unavailable", "OpenUsage: bridge indisponível (fallback ativo)")]
    [InlineData(false, 0, "too_large", "OpenUsage: resposta muito grande (fallback ativo)")]
    [InlineData(false, 0, "http_503", "OpenUsage: erro HTTP (503)")]
    [InlineData(false, 0, "unknown", "OpenUsage: indisponível (fallback ativo)")]
    public void FormatOpenUsageStatus_FormatsExpectedLabel(bool connected, int accounts, string? error, string expected)
    {
        Assert.Equal(expected, PairingHelpers.FormatOpenUsageStatus(connected, accounts, error));
    }
}
