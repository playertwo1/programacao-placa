# Instala o app de bandeja da Placa de Programação neste PC.
# - Compila o exe e copia para %LOCALAPPDATA%\ProgramacaoPlaca (junto com o tokenserver),
#   assim o app não depende da pasta do repositório.
# - Registra o início automático com o Windows e um atalho no Menu Iniciar.
# Rode de novo para atualizar depois de mudar o código.
$ErrorActionPreference = "Stop"
$dir = Split-Path -Parent $MyInvocation.MyCommand.Path
$repo = (Resolve-Path (Join-Path $dir "..\..")).Path
$dest = Join-Path $env:LOCALAPPDATA "ProgramacaoPlaca"
$exe = Join-Path $dest "ProgramacaoPlacaTray.exe"
$prebuiltExe = Join-Path $dir "ProgramacaoPlacaTray.exe"

$pythonCandidates = @()
foreach ($pathEntry in ($env:PATH -split [IO.Path]::PathSeparator)) {
    if ($pathEntry -and $pathEntry -notmatch "WindowsApps") {
        $pythonCandidates += Join-Path $pathEntry.Trim('"') "python.exe"
    }
}
$pythonRoot = Join-Path $env:LOCALAPPDATA "Programs\Python"
if (Test-Path -LiteralPath $pythonRoot) {
    $pythonCandidates += Get-ChildItem -LiteralPath $pythonRoot -Directory -Filter "Python312" |
        ForEach-Object { Join-Path $_.FullName "python.exe" }
}
$python312 = $pythonCandidates | Where-Object { Test-Path -LiteralPath $_ } |
    Where-Object { (& $_ -c "import sys; print(f'{sys.version_info.major}.{sys.version_info.minor}')") -eq "3.12" } |
    Select-Object -First 1
if (-not $python312) {
    Add-Type -AssemblyName PresentationFramework
    [System.Windows.MessageBox]::Show(
        "Instale o Python 3.12 e execute este instalador novamente.",
        "Python 3.12 necessário", "OK", "Warning"
    ) | Out-Null
    throw "Python 3.12 não foi encontrado."
}

if (-not (Test-Path -LiteralPath $prebuiltExe)) {
    $prebuiltExe = Join-Path $dir "dist\ProgramacaoPlacaTray.exe"
}
if (-not (Test-Path -LiteralPath $prebuiltExe)) {
    Write-Output "Compilando..."
    Push-Location $dir
    try {
        dotnet publish ProgramacaoPlacaTray.csproj -c Release -r win-x64 --self-contained true -o dist | Out-Host
        if ($LASTEXITCODE -ne 0) { throw "dotnet publish falhou" }
    } finally { Pop-Location }
    $prebuiltExe = Join-Path $dir "dist\ProgramacaoPlacaTray.exe"
}

Write-Output "Parando instância antiga..."
Get-Process ProgramacaoPlacaTray -ErrorAction SilentlyContinue |
    Where-Object { $_.Path -eq $exe } | Stop-Process -Force
$scriptInstalado = Join-Path $dest 'tools\tokenserver\tokenserver.py'
Get-CimInstance Win32_Process -Filter "Name='python.exe'" |
    Where-Object { $_.CommandLine -like "*$scriptInstalado*" } |
    ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
Start-Sleep -Milliseconds 800

Write-Output "Copiando para $dest ..."
$ts = Join-Path $dest "tools\tokenserver"
New-Item -ItemType Directory -Force $ts | Out-Null
for ($tentativa = 0; ; $tentativa++) {
    try {
        Copy-Item $prebuiltExe $exe -Force -ErrorAction Stop
        break
    } catch [System.IO.IOException] {
        if ($tentativa -ge 30) { throw }
        Start-Sleep -Seconds 1
    }
}
Copy-Item (Join-Path $repo "tools\tokenserver\*.py") $ts -Force
$secret = Join-Path $repo "tools\relay\segredo.json"
if (Test-Path $secret) {
    New-Item -ItemType Directory -Force (Join-Path $dest "tools\relay") | Out-Null
    Copy-Item $secret (Join-Path $dest "tools\relay\segredo.json") -Force
}

Write-Output "Registrando início automático..."
Set-ItemProperty "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run" -Name "ProgramacaoPlacaTray" -Value "`"$exe`""

$lnk = Join-Path ([Environment]::GetFolderPath("Programs")) "Programação Placa.lnk"
$sh = New-Object -ComObject WScript.Shell
$s = $sh.CreateShortcut($lnk)
$s.TargetPath = $exe
$s.WorkingDirectory = $dest
$s.Save()

Write-Output "Registrando tarefa agendada (abre no login e reabre se fechar)..."
$taskName = "ProgramacaoPlacaTray"
$action = New-ScheduledTaskAction -Execute $exe -WorkingDirectory $dest
$logon = New-ScheduledTaskTrigger -AtLogOn -User $env:USERNAME
$watch = New-ScheduledTaskTrigger -Once -At (Get-Date).AddMinutes(1) -RepetitionInterval (New-TimeSpan -Minutes 5)
$settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries `
    -StartWhenAvailable -MultipleInstances IgnoreNew -ExecutionTimeLimit ([TimeSpan]::Zero)
$settings.Priority = 5  # Prioridade normal para o app e o Python.
$principal = New-ScheduledTaskPrincipal -UserId $env:USERNAME -LogonType Interactive -RunLevel Limited
Register-ScheduledTask -TaskName $taskName -Action $action -Trigger @($logon, $watch) `
    -Settings $settings -Principal $principal -Force | Out-Null

Write-Output "Iniciando..."
# Pelo Agendador, para o app não ficar preso ao terminal que rodou o instalador.
Start-ScheduledTask -TaskName $taskName
Write-Output "Instalado: $exe"
