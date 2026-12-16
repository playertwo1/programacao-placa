#if WINDOWS_FORMS_TESTS
using System.Runtime.ExceptionServices;
using System.Runtime.InteropServices;
using System.Runtime.Versioning;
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
