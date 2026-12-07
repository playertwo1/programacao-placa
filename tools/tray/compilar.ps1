# Compila ProgramacaoPlacaTray.exe (single-file) em tools/tray/dist/
$ErrorActionPreference = "Stop"
$dir = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $dir
python gerar_icones.py
dotnet publish ProgramacaoPlacaTray.csproj -c Release -r win-x64 --no-self-contained -o dist
Write-Output "Pronto: $dir\dist\ProgramacaoPlacaTray.exe"
