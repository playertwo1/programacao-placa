#if WINDOWS_FORMS_TESTS
using System.Net;
using System.Net.Http;
using System.Runtime.ExceptionServices;
using System.Runtime.InteropServices;
using System.Runtime.Versioning;
using System.Text;
using System.Windows.Forms;
using Xunit;

namespace ProgramacaoPlacaTray.Tests;

[SupportedOSPlatform("windows")]
public sealed class PairingDialogTests
{
    private const string ValidHexKey = "a4f9c2e81b7d30549e6a1f8c2d4b7e90a1c3f5e7890b2d4f6a8c0e2b4d6f8a1c";

    private static void RunOnStaThread(Action action)
    {
        ExceptionDispatchInfo? captured = null;
        var thread = new Thread(() =>
        {
            try
            {
                action();
            }
            catch (Exception ex)
            {
                captured = ExceptionDispatchInfo.Capture(ex);
            }
        })
        {
            IsBackground = true
        };
        thread.SetApartmentState(ApartmentState.STA);
        thread.Start();
        thread.Join();
        captured?.Throw();
    }

    private static void RunAsyncOnStaThread(Func<Task> action)
    {
        ExceptionDispatchInfo? captured = null;
        var thread = new Thread(() =>
        {
            var prevCtx = SynchronizationContext.Current;
            var wfCtx = new WindowsFormsSynchronizationContext();
            SynchronizationContext.SetSynchronizationContext(wfCtx);
            try
            {
                var task = action();
                while (!task.IsCompleted)
                {
                    Application.DoEvents();
                    Thread.Sleep(5);
                }
                task.GetAwaiter().GetResult();
            }
            catch (Exception ex)
            {
                captured = ExceptionDispatchInfo.Capture(ex);
            }
            finally
            {
                SynchronizationContext.SetSynchronizationContext(prevCtx);
                wfCtx.Dispose();
            }
        })
        {
            IsBackground = true
        };
        thread.SetApartmentState(ApartmentState.STA);
        thread.Start();
        thread.Join();
        captured?.Throw();
    }

    private sealed class StubHttpMessageHandler : HttpMessageHandler
    {
        private readonly Func<HttpRequestMessage, HttpResponseMessage> _responder;

        public StubHttpMessageHandler(Func<HttpRequestMessage, HttpResponseMessage> responder)
        {
            _responder = responder;
        }

        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken cancellationToken)
        {
            return Task.FromResult(_responder(request));
        }
    }

    [Fact]
    public void PairingDialog_UsesDpiScalingFlowLayoutAndTaskbarIcon()
    {
        RunOnStaThread(() =>
        {
            using var dialog = new PairingDialog("192.168.1.42", 8737, isPaired: false, Path.GetTempFileName());
            dialog.CreateControl();
            dialog.PerformLayout();

            Assert.Equal(AutoScaleMode.Dpi, dialog.AutoScaleMode);
            Assert.True(dialog.AutoSize);
            Assert.Equal(AutoSizeMode.GrowAndShrink, dialog.AutoSizeMode);
            Assert.True(dialog.ShowInTaskbar);
            Assert.NotNull(dialog.Icon);
            Assert.Equal(FormBorderStyle.FixedDialog, dialog.FormBorderStyle);
            Assert.IsType<TableLayoutPanel>(dialog.RootLayout);
            Assert.IsType<FlowLayoutPanel>(dialog.CopyActionsFlow);
            Assert.Equal("http://192.168.1.42:8737/api/tokens", dialog.TokenUrlTextBox.Text);
            Assert.Equal("http://192.168.1.42:8737", dialog.BridgeUrlTextBox.Text);

            AssertNoOverlappingSiblingControls(dialog.RootLayout);
        });
    }

    [Fact]
    public void ToggleKeyVisibility_SwitchesMaskWithoutClearingTextOrValidationState()
    {
        RunOnStaThread(() =>
        {
            using var dialog = new PairingDialog("192.168.1.42", 8737, isPaired: false, Path.GetTempFileName());
            dialog.KeyTextBox.Text = ValidHexKey;

            Assert.Equal('•', dialog.KeyTextBox.PasswordChar);
            Assert.Equal("Mostrar", dialog.ToggleKeyButton.Text);
            Assert.True(dialog.SaveButton.Enabled);
            Assert.Equal(PairingHelpers.ValidKeyMessage, dialog.ValidationLabel.Text);

            dialog.ToggleKeyVisibility();

            Assert.Equal('\0', dialog.KeyTextBox.PasswordChar);
            Assert.Equal("Ocultar", dialog.ToggleKeyButton.Text);
            Assert.Equal(ValidHexKey, dialog.KeyTextBox.Text);
            Assert.True(dialog.SaveButton.Enabled);
            Assert.Equal(PairingHelpers.ValidKeyMessage, dialog.ValidationLabel.Text);

            dialog.ToggleKeyVisibility();

            Assert.Equal('•', dialog.KeyTextBox.PasswordChar);
            Assert.Equal("Mostrar", dialog.ToggleKeyButton.Text);
            Assert.Equal(ValidHexKey, dialog.KeyTextBox.Text);
            Assert.True(dialog.SaveButton.Enabled);
        });
    }

    [Fact]
    public void CopyWithFeedback_WhenClipboardThrows_ShowsInlineWarningAndAllowsRetry()
    {
        RunOnStaThread(() =>
        {
            bool shouldFail = true;
            string? copied = null;
            using var dialog = new PairingDialog(
                "192.168.1.42",
                8737,
                isPaired: false,
                Path.GetTempFileName(),
                clipboardSetter: text =>
                {
                    if (shouldFail)
                    {
                        throw new ExternalException("Clipboard locked by another process");
                    }
                    copied = text;
                });

            dialog.Show();
            dialog.KeyTextBox.Text = ValidHexKey;
            dialog.CopyWithFeedback(dialog.TokenUrlTextBox.Text, dialog.CopyTokenButton, "Copiar");

            Assert.True(dialog.CopyFeedbackLabel.Visible);
            Assert.Equal(PairingDialog.CopyErrorMessage, dialog.CopyFeedbackLabel.Text);
            Assert.Equal(PairingDialog.ErrorColor, dialog.CopyFeedbackLabel.ForeColor);
            Assert.DoesNotContain(ValidHexKey, dialog.CopyFeedbackLabel.Text, StringComparison.OrdinalIgnoreCase);
            Assert.True(dialog.CopyTokenButton.Enabled);
            Assert.Equal("Copiar", dialog.CopyTokenButton.Text);

            // Retry after clipboard lock clears.
            shouldFail = false;
            dialog.CopyWithFeedback(dialog.TokenUrlTextBox.Text, dialog.CopyTokenButton, "Copiar");

            Assert.Equal(dialog.TokenUrlTextBox.Text, copied);
            Assert.Equal("Copiado", dialog.CopyTokenButton.Text);
            Assert.Equal(PairingDialog.CopySuccessMessage, dialog.CopyFeedbackLabel.Text);
            Assert.Equal(PairingDialog.SuccessColor, dialog.CopyFeedbackLabel.ForeColor);
        });
    }

    [Fact]
    public void SaveButton_UsesLowEmphasisDisabledColorsAndSwitchesToAmberWhenValid()
    {
        RunOnStaThread(() =>
        {
            using var dialog = new PairingDialog("192.168.1.42", 8737, isPaired: false, Path.GetTempFileName());

            Assert.False(dialog.SaveButton.Enabled);
            Assert.Equal(PairingDialog.DisabledSaveBack, dialog.SaveButton.BackColor);
            Assert.Equal(PairingDialog.DisabledSaveText, dialog.SaveButton.ForeColor);
            Assert.NotEqual(PairingDialog.AccentAmber, dialog.SaveButton.BackColor);

            dialog.KeyTextBox.Text = ValidHexKey;

            Assert.True(dialog.SaveButton.Enabled);
            Assert.Equal(PairingDialog.AccentAmber, dialog.SaveButton.BackColor);
            Assert.Equal(PairingDialog.AccentTextDark, dialog.SaveButton.ForeColor);

            dialog.KeyTextBox.Text = "invalid";

            Assert.False(dialog.SaveButton.Enabled);
            Assert.Equal(PairingDialog.DisabledSaveBack, dialog.SaveButton.BackColor);
            Assert.Equal(PairingDialog.DisabledSaveText, dialog.SaveButton.ForeColor);
        });
    }

    [Fact]
    public void Dispose_DisposesAllCustomFontsAndActiveTimersWithoutThrowing()
    {
        RunOnStaThread(() =>
        {
            var dialog = new PairingDialog(
                "192.168.1.42",
                8737,
                isPaired: true,
                Path.GetTempFileName(),
                clipboardSetter: _ => { });

            var trackedFonts = dialog.OwnedFonts.ToList();
            Assert.True(trackedFonts.Count >= 6);

            // Start an active feedback timer before disposal.
            dialog.CopyWithFeedback(dialog.TokenUrlTextBox.Text, dialog.CopyTokenButton, "Copiar");
            Assert.Equal(1, dialog.ActiveFeedbackTimerCount);

            dialog.Dispose();
            // Second dispose must be a safe no-op.
            dialog.Dispose();

            Assert.Equal(0, dialog.ActiveFeedbackTimerCount);
            Assert.Empty(dialog.OwnedFonts);
            foreach (var font in trackedFonts)
            {
                Assert.Throws<ArgumentException>(() => _ = font.Height);
            }
        });
    }

    [Fact]
    public void ManualIpValidation_ShowsInlineErrorBelowInputAndClearsOnValidIpOrAdapterMode()
    {
        RunOnStaThread(() =>
        {
            using var dialog = new PairingDialog("192.168.1.42", 8737, isPaired: false, Path.GetTempFileName());
            dialog.Show();
            dialog.KeyTextBox.Text = ValidHexKey;

            dialog.ToggleManualIpMode();
            dialog.ManualIpTextBox.Text = "192.168.1.999";
            dialog.PerformLayout();

            Assert.True(dialog.ManualIpErrorLabel.Visible);
            Assert.Equal(PairingDialog.InvalidManualIpMessage, dialog.ManualIpErrorLabel.Text);
            Assert.Equal(PairingDialog.ErrorColor, dialog.ManualIpErrorLabel.ForeColor);
            Assert.False(dialog.CopyFeedbackLabel.Visible);
            Assert.False(dialog.SaveButton.Enabled);
            Assert.True(dialog.ManualIpErrorLabel.Top >= dialog.ManualIpTextBox.Bottom);
            AssertNoOverlappingSiblingControls(dialog.RootLayout);

            // Entering a valid IPv4 clears the inline error and re-enables save.
            dialog.ManualIpTextBox.Text = "192.168.1.50";
            dialog.PerformLayout();

            Assert.False(dialog.ManualIpErrorLabel.Visible);
            Assert.False(dialog.CopyFeedbackLabel.Visible);
            Assert.True(dialog.SaveButton.Enabled);

            // Invalid again, then switching back to detected adapter hides the error.
            dialog.ManualIpTextBox.Text = "999.0.0.1";
            Assert.True(dialog.ManualIpErrorLabel.Visible);

            dialog.ToggleManualIpMode();
            dialog.PerformLayout();

            Assert.False(dialog.ManualIpErrorLabel.Visible);
            Assert.False(dialog.CopyFeedbackLabel.Visible);
            Assert.True(dialog.SaveButton.Enabled);
            AssertNoOverlappingSiblingControls(dialog.RootLayout);
        });
    }

    [Fact]
    public void PasteKeyFromClipboard_RoutesErrorsToValidationLabelWithoutShiftingStep1()
    {
        RunOnStaThread(() =>
        {
            bool containsText = false;
            string clipboardText = string.Empty;
            bool throwOnRead = false;

            using var dialog = new PairingDialog(
                "192.168.1.42",
                8737,
                isPaired: false,
                Path.GetTempFileName(),
                clipboardContainsText: () =>
                {
                    if (throwOnRead)
                    {
                        throw new ExternalException("Clipboard locked");
                    }
                    return containsText;
                },
                clipboardGetter: () => clipboardText);

            dialog.Show();
            dialog.PerformLayout();
            var step1BoundsBefore = dialog.CopyActionsFlow.Bounds;

            // 1. Non-text clipboard
            dialog.PasteKeyFromClipboard();
            Assert.Equal(PairingDialog.ClipboardNoTextMessage, dialog.ValidationLabel.Text);
            Assert.Equal(PairingDialog.ErrorColor, dialog.ValidationLabel.ForeColor);
            Assert.False(dialog.CopyFeedbackLabel.Visible);
            Assert.Equal(step1BoundsBefore, dialog.CopyActionsFlow.Bounds);
            AssertNoOverlappingSiblingControls(dialog.RootLayout);

            // 2. Empty/whitespace clipboard
            containsText = true;
            clipboardText = "   ";
            dialog.PasteKeyFromClipboard();
            Assert.Equal(PairingDialog.ClipboardEmptyMessage, dialog.ValidationLabel.Text);
            Assert.Equal(PairingDialog.ErrorColor, dialog.ValidationLabel.ForeColor);
            Assert.False(dialog.CopyFeedbackLabel.Visible);
            Assert.Equal(step1BoundsBefore, dialog.CopyActionsFlow.Bounds);

            // 3. Clipboard read exception
            throwOnRead = true;
            dialog.PasteKeyFromClipboard();
            Assert.Equal(PairingDialog.ClipboardReadErrorMessage, dialog.ValidationLabel.Text);
            Assert.Equal(PairingDialog.ErrorColor, dialog.ValidationLabel.ForeColor);
            Assert.False(dialog.CopyFeedbackLabel.Visible);
            Assert.Equal(step1BoundsBefore, dialog.CopyActionsFlow.Bounds);

            // 4. Editing key text clears the paste error
            dialog.KeyTextBox.Text = ValidHexKey;
            Assert.Equal(PairingHelpers.ValidKeyMessage, dialog.ValidationLabel.Text);
            Assert.Equal(PairingDialog.ValidColor, dialog.ValidationLabel.ForeColor);

            // 5. Subsequent paste error cleared when pasting the same key again
            throwOnRead = false;
            containsText = false;
            dialog.PasteKeyFromClipboard();
            Assert.Equal(PairingDialog.ClipboardNoTextMessage, dialog.ValidationLabel.Text);

            containsText = true;
            clipboardText = ValidHexKey;
            dialog.PasteKeyFromClipboard();
            Assert.Equal(PairingHelpers.ValidKeyMessage, dialog.ValidationLabel.Text);
            Assert.Equal(PairingDialog.ValidColor, dialog.ValidationLabel.ForeColor);
            Assert.False(dialog.CopyFeedbackLabel.Visible);
            AssertNoOverlappingSiblingControls(dialog.RootLayout);
        });
    }

    [Fact]
    public void SaveKeyAsync_AllFourFailurePaths_ShowErrorInFooterBannerWithoutShiftingSteps()
    {
        RunAsyncOnStaThread(async () =>
        {
            string expectedHint = PairingHelpers.FormatKeyHint(ValidHexKey);
            string tempDir = Path.Combine(Path.GetTempPath(), $"tray-test-{Guid.NewGuid():N}");
            Directory.CreateDirectory(tempDir);

            try
            {
                // Path 1: Disk write failure (pairingPath points to an existing directory)
                using (var diskFailDialog = new PairingDialog("192.168.1.42", 8737, isPaired: false, tempDir))
                {
                    diskFailDialog.Show();
                    diskFailDialog.KeyTextBox.Text = ValidHexKey;
                    diskFailDialog.PerformLayout();
                    int step1Top = diskFailDialog.CopyActionsFlow.Top;
                    int step2Top = diskFailDialog.ValidationLabel.Top;

                    await diskFailDialog.SaveKeyAsync();

                    Assert.True(diskFailDialog.SaveErrorBanner.Visible);
                    Assert.Contains("pairing.json", diskFailDialog.SaveErrorLabel.Text, StringComparison.OrdinalIgnoreCase);
                    Assert.Equal(PairingDialog.ErrorColor, diskFailDialog.SaveErrorLabel.ForeColor);
                    Assert.DoesNotContain(ValidHexKey, diskFailDialog.SaveErrorLabel.Text, StringComparison.OrdinalIgnoreCase);
                    Assert.False(diskFailDialog.CopyFeedbackLabel.Visible);
                    Assert.Equal(step1Top, diskFailDialog.CopyActionsFlow.Top);
                    Assert.Equal(step2Top, diskFailDialog.ValidationLabel.Top);
                    Assert.True(diskFailDialog.SaveErrorBanner.Top >= diskFailDialog.ValidationLabel.Bottom);
                    AssertNoOverlappingSiblingControls(diskFailDialog.RootLayout);

                    // Editing key clears the save error banner.
                    diskFailDialog.KeyTextBox.Text = "abc";
                    Assert.False(diskFailDialog.SaveErrorBanner.Visible);
                }

                // Paths 2, 3, 4: Server verification failures with mocked HttpClient
                string pairingFile = Path.Combine(tempDir, "pairing.json");
                var adapters = new[]
                {
                    new LanAdapterInfo("eth0", "Ethernet", "LAN", "192.168.1.42", true, false, 1500, true)
                };
                var settings = new TraySettings { SelectedIp = "192.168.1.42" };

                // Path 2: Local server unreachable
                using (var http = new HttpClient(new StubHttpMessageHandler(_ =>
                    new HttpResponseMessage(HttpStatusCode.ServiceUnavailable))))
                using (var dialog = new PairingDialog(adapters, settings, string.Empty, 8737, false, null, pairingFile, http))
                {
                    dialog.Show();
                    dialog.KeyTextBox.Text = ValidHexKey;
                    int step1Top = dialog.CopyActionsFlow.Top;
                    int step2Top = dialog.ValidationLabel.Top;

                    await dialog.SaveKeyAsync();

                    Assert.True(dialog.SaveErrorBanner.Visible);
                    Assert.Contains("127.0.0.1:8737", dialog.SaveErrorLabel.Text, StringComparison.Ordinal);
                    Assert.DoesNotContain(ValidHexKey, dialog.SaveErrorLabel.Text, StringComparison.OrdinalIgnoreCase);
                    Assert.False(dialog.CopyFeedbackLabel.Visible);
                    Assert.Equal(step1Top, dialog.CopyActionsFlow.Top);
                    Assert.Equal(step2Top, dialog.ValidationLabel.Top);
                    AssertNoOverlappingSiblingControls(dialog.RootLayout);
                }

                // Path 3: Local server reports mismatched key hint
                using (var http = new HttpClient(new StubHttpMessageHandler(_ =>
                    new HttpResponseMessage(HttpStatusCode.OK)
                    {
                        Content = new StringContent(
                            "{\"ok\":true,\"service\":\"tokenserver\",\"pairing\":{\"configured\":true,\"key_hint\":\"0000...ffff\"}}",
                            Encoding.UTF8,
                            "application/json")
                    })))
                using (var dialog = new PairingDialog(adapters, settings, string.Empty, 8737, false, null, pairingFile, http))
                {
                    dialog.Show();
                    dialog.KeyTextBox.Text = ValidHexKey;
                    int step1Top = dialog.CopyActionsFlow.Top;
                    int step2Top = dialog.ValidationLabel.Top;

                    await dialog.SaveKeyAsync();

                    Assert.True(dialog.SaveErrorBanner.Visible);
                    Assert.Contains("0000...ffff", dialog.SaveErrorLabel.Text, StringComparison.Ordinal);
                    Assert.DoesNotContain(ValidHexKey, dialog.SaveErrorLabel.Text, StringComparison.OrdinalIgnoreCase);
                    Assert.False(dialog.CopyFeedbackLabel.Visible);
                    Assert.Equal(step1Top, dialog.CopyActionsFlow.Top);
                    Assert.Equal(step2Top, dialog.ValidationLabel.Top);
                    AssertNoOverlappingSiblingControls(dialog.RootLayout);
                }

                // Path 4: Local server OK, but LAN IP unreachable / firewall
                using (var http = new HttpClient(new StubHttpMessageHandler(req =>
                {
                    if (req.RequestUri?.Host == "127.0.0.1")
                    {
                        return new HttpResponseMessage(HttpStatusCode.OK)
                        {
                            Content = new StringContent(
                                $"{{\"ok\":true,\"service\":\"tokenserver\",\"pairing\":{{\"configured\":true,\"key_hint\":\"{expectedHint}\"}}}}",
                                Encoding.UTF8,
                                "application/json")
                        };
                    }
                    return new HttpResponseMessage(HttpStatusCode.ServiceUnavailable);
                })))
                using (var dialog = new PairingDialog(adapters, settings, string.Empty, 8737, false, null, pairingFile, http))
                {
                    dialog.Show();
                    dialog.KeyTextBox.Text = ValidHexKey;
                    int step1Top = dialog.CopyActionsFlow.Top;
                    int step2Top = dialog.ValidationLabel.Top;

                    await dialog.SaveKeyAsync();

                    Assert.True(dialog.SaveErrorBanner.Visible);
                    Assert.Contains("192.168.1.42:8737", dialog.SaveErrorLabel.Text, StringComparison.Ordinal);
                    Assert.Contains("Firewall", dialog.SaveErrorLabel.Text, StringComparison.OrdinalIgnoreCase);
                    Assert.DoesNotContain(ValidHexKey, dialog.SaveErrorLabel.Text, StringComparison.OrdinalIgnoreCase);
                    Assert.False(dialog.CopyFeedbackLabel.Visible);
                    Assert.Equal(step1Top, dialog.CopyActionsFlow.Top);
                    Assert.Equal(step2Top, dialog.ValidationLabel.Top);
                    AssertNoOverlappingSiblingControls(dialog.RootLayout);

                    // Editing manual IP clears the save error banner.
                    dialog.ToggleManualIpMode();
                    Assert.False(dialog.SaveErrorBanner.Visible);

                    // Re-trigger save error in manual IP mode, then verify editing ManualIpTextBox clears it.
                    dialog.ManualIpTextBox.Text = "192.168.1.42";
                    await dialog.SaveKeyAsync();
                    Assert.True(dialog.SaveErrorBanner.Visible);

                    dialog.ManualIpTextBox.Text = "192.168.1.43";
                    Assert.False(dialog.SaveErrorBanner.Visible);
                }
            }
            finally
            {
                try
                {
                    Directory.Delete(tempDir, recursive: true);
                }
                catch
                {
                }
            }
        });
    }

    [Fact]
    public void ApplyDpiWrappingWidths_ScalesManualIpAndSaveErrorLabelsWithoutOverlap()
    {
        RunAsyncOnStaThread(async () =>
        {
            string tempDir = Path.Combine(Path.GetTempPath(), $"tray-dpi-{Guid.NewGuid():N}");
            Directory.CreateDirectory(tempDir);

            try
            {
                using var dialog = new PairingDialog("192.168.1.42", 8737, isPaired: false, tempDir);
                dialog.Show();
                dialog.KeyTextBox.Text = ValidHexKey;

                // Trigger save error banner and verify DPI wrap widths + non-overlapping layout.
                await dialog.SaveKeyAsync();
                Assert.True(dialog.SaveErrorBanner.Visible);
                dialog.ApplyDpiWrappingWidths();
                dialog.PerformLayout();

                Assert.Equal(dialog.LogicalToDeviceUnits(496), dialog.ManualIpErrorLabel.MaximumSize.Width);
                Assert.Equal(dialog.LogicalToDeviceUnits(460), dialog.SaveErrorLabel.MaximumSize.Width);
                Assert.Equal(dialog.LogicalToDeviceUnits(340), dialog.CopyFeedbackLabel.MaximumSize.Width);
                AssertNoOverlappingSiblingControls(dialog.RootLayout);

                // Trigger manual IP error and verify DPI wrap widths + non-overlapping layout.
                dialog.ToggleManualIpMode();
                dialog.ManualIpTextBox.Text = "invalid-ip";
                Assert.True(dialog.ManualIpErrorLabel.Visible);
                dialog.ApplyDpiWrappingWidths();
                dialog.PerformLayout();

                Assert.Equal(dialog.LogicalToDeviceUnits(496), dialog.ManualIpErrorLabel.MaximumSize.Width);
                AssertNoOverlappingSiblingControls(dialog.RootLayout);
            }
            finally
            {
                try
                {
                    Directory.Delete(tempDir, recursive: true);
                }
                catch
                {
                }
            }
        });
    }

    private static void AssertNoOverlappingSiblingControls(Control container)
    {
        var visibleChildren = container.Controls
            .Cast<Control>()
            .Where(c => c.Visible && c.Width > 0 && c.Height > 0)
            .ToList();

        for (int i = 0; i < visibleChildren.Count; i++)
        {
            for (int j = i + 1; j < visibleChildren.Count; j++)
            {
                var a = visibleChildren[i].Bounds;
                var b = visibleChildren[j].Bounds;
                Assert.False(
                    a.IntersectsWith(b),
                    $"Controls '{visibleChildren[i].GetType().Name}' ({a}) and '{visibleChildren[j].GetType().Name}' ({b}) overlap inside '{container.GetType().Name}'.");
            }
        }

        foreach (Control child in container.Controls)
        {
            if (child.HasChildren)
            {
                AssertNoOverlappingSiblingControls(child);
            }
        }
    }
}
#endif
