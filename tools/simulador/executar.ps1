# Abre o simulador. Uso: .\executar.ps1 [-Produto trabalho]
param([string]$Produto = "")
$env:PATH = "C:\msys64\ucrt64\bin;$env:PATH"
Set-Location $PSScriptRoot
$dir = if ($Produto) { "build-$Produto" } else { "build" }
& ".\$dir\simulador.exe"
