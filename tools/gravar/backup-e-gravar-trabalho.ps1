# Backup completo da flash da placa e gravação do firmware Trabalho (só o app, sem mexer em bootloader, partições, NVS nem FAT).
# Uso: .\backup-e-gravar-trabalho.ps1 [-Porta COM7] [-SoBackup]
# Autorização do Rafael registrada em docs/roadmap/dois-firmwares/F-FUNDACAO.md (02/12/2026).
param([string]$Porta = "COM7", [switch]$SoBackup)
$ErrorActionPreference = "Stop"
$raiz = (Resolve-Path "$PSScriptRoot\..\..").Path
. "$HOME\esp\esp-idf-v6.1.1\export.ps1" *> $null
if (-not (Get-CimInstance Win32_SerialPort | Where-Object DeviceID -eq $Porta) -and -not [System.IO.Ports.SerialPort]::GetPortNames().Contains($Porta)) {
    throw "A placa não está em $Porta. Ligue a USB (ou segure BOOT e ligue) e confira a porta."
}
$destino = Join-Path $HOME "backups-placa"
New-Item -ItemType Directory -Force $destino | Out-Null
$carimbo = Get-Date -Format "yyyyMMdd-HHmmss"
$arq = Join-Path $destino "flash-completa-$carimbo.bin"

Write-Host "1/3 Lendo a flash inteira (16 MB) de $Porta para $arq ..."
python -m esptool --chip esp32s3 -p $Porta -b 460800 read-flash 0 ALL $arq
if ($LASTEXITCODE -ne 0) { throw "falha ao ler a flash; nada foi gravado" }
$hash = (Get-FileHash $arq -Algorithm SHA256).Hash
"$hash  $(Split-Path $arq -Leaf)" | Out-File "$arq.sha256" -Encoding ascii
$tam = (Get-Item $arq).Length
Write-Host "Backup pronto: $tam bytes, SHA-256 $hash"
if ($tam -ne 16MB) { throw "tamanho inesperado ($tam); não vou gravar" }
if ($SoBackup) { return }

$bin = Join-Path $raiz "firmware\build\trabalho\bento_trabalho.bin"
if (-not (Test-Path $bin)) { throw "compile antes: idf.py -B build/trabalho -DPRODUTO=trabalho ... build" }
Write-Host "2/3 Gravando só o app em 0x10000 ($bin)"
python -m esptool --chip esp32s3 -p $Porta -b 460800 write-flash 0x10000 $bin
if ($LASTEXITCODE -ne 0) { throw "falha ao gravar; restaure com: python -m esptool --chip esp32s3 -p $Porta write-flash 0 $arq" }
Write-Host "3/3 Pronto. Para voltar ao firmware anterior: python -m esptool --chip esp32s3 -p $Porta write-flash 0 $arq"
