$ErrorActionPreference = "Stop"
$payload = Join-Path $PSScriptRoot "ProgramacaoPlaca-payload.zip"
$work = Join-Path $env:TEMP ("ProgramacaoPlacaSetup-" + [guid]::NewGuid().ToString("N"))
try {
    Expand-Archive -LiteralPath $payload -DestinationPath $work
    $installer = Join-Path $work "tools\tray\instalar.ps1"
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $installer
    if ($LASTEXITCODE -ne 0) { throw "A instalação falhou. Código $LASTEXITCODE." }
} catch {
    Add-Type -AssemblyName PresentationFramework
    [System.Windows.MessageBox]::Show($_.Exception.Message, "Instalação da Programação Placa", "OK", "Error") | Out-Null
    exit 1
} finally {
    if (Test-Path -LiteralPath $work) {
        Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
    }
}
