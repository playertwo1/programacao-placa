$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$tray = $PSScriptRoot
$version = if ($args.Count -gt 0) { $args[0] } else { "1.0.0" }
$stage = Join-Path $tray ("release-stage-$version-" + (Get-Date -Format "yyyyMMdd-HHmmss"))
$payloadRoot = Join-Path $stage "payload"
$output = Join-Path $tray "release"

if (Test-Path -LiteralPath $stage) { throw "Pasta de preparação já existe. Preserve ou renomeie antes de gerar de novo: $stage" }
if (Test-Path -LiteralPath (Join-Path $output "ProgramacaoPlaca-Setup.exe")) { throw "O instalador anterior já existe em $output. Preserve ou renomeie antes de gerar de novo." }
New-Item -ItemType Directory -Force $payloadRoot, $output | Out-Null
Push-Location $tray
try {
    dotnet publish ProgramacaoPlacaTray.csproj -c Release -r win-x64 --self-contained true -p:PublishSingleFile=true -o (Join-Path $payloadRoot "tools\tray") | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "dotnet publish falhou" }
} finally { Pop-Location }
New-Item -ItemType Directory -Force (Join-Path $payloadRoot "tools\tokenserver") | Out-Null
Copy-Item (Join-Path $repo "tools\tokenserver\*.py") (Join-Path $payloadRoot "tools\tokenserver") -Force
Copy-Item (Join-Path $tray "instalar.ps1") (Join-Path $payloadRoot "tools\tray\instalar.ps1") -Force
$zip = Join-Path $stage "ProgramacaoPlaca-payload.zip"
Compress-Archive -Path (Join-Path $payloadRoot "tools") -DestinationPath $zip -CompressionLevel Optimal
$package = Join-Path $stage "ProgramacaoPlaca-Setup.sed"
$target = Join-Path $output "ProgramacaoPlaca-Setup.exe"
$targetSed = $target
$sed = @"
[Version]
Class=IEXPRESS
SEDVersion=3
[Options]
PackagePurpose=InstallApp
ShowInstallProgramWindow=1
HideExtractAnimation=1
UseLongFileName=1
InsideCompressed=0
CAB_FixedSize=0
CAB_ResvCodeSigning=0
RebootMode=N
InstallPrompt=
DisplayLicense=
FinishMessage=
TargetName=$targetSed
FriendlyName=Programacao Placa
AppLaunched=powershell.exe -NoProfile -ExecutionPolicy Bypass -File instalar-pacote.ps1
PostInstallCmd=<None>
AdminQuietInstCmd=
UserQuietInstCmd=
SourceFiles=SourceFiles
[Strings]
FILE0="ProgramacaoPlaca-payload.zip"
FILE1="instalar-pacote.ps1"
[SourceFiles]
SourceFiles0=$stage
SourceFiles1=$tray
[SourceFiles0]
%FILE0%=
[SourceFiles1]
%FILE1%=
"@
[IO.File]::WriteAllText($package, $sed, [Text.Encoding]::ASCII)
$null = Start-Process -FilePath "$env:WINDIR\System32\iexpress.exe" -ArgumentList @("/N", "/Q", "/M", "`"$package`"") -PassThru
$deadline = (Get-Date).AddMinutes(3)
$stableSize = 0
$stableSamples = 0
while ((Get-Date) -lt $deadline -and $stableSamples -lt 4) {
    Start-Sleep -Seconds 2
    if (Test-Path -LiteralPath $target) {
        $size = (Get-Item -LiteralPath $target).Length
        if ($size -gt 5MB -and $size -eq $stableSize) { $stableSamples++ } else { $stableSamples = 0 }
        $stableSize = $size
    }
}
if ($stableSamples -lt 4) {
    throw "IExpress não concluiu um instalador estável em até três minutos."
}
Get-ChildItem -LiteralPath $output -File -Filter "~ProgramacaoPlaca-Setup.*" |
    Remove-Item -Force
Write-Output "Instalador criado: $target"
Write-Output "Versão para a Release: v$version"
Write-Output "Tamanho: $([math]::Round((Get-Item $target).Length / 1MB, 1)) MB"
Remove-Item -LiteralPath $stage -Recurse -Force
