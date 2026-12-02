# Abre o simulador. Uso: .\executar.ps1
$env:PATH = "C:\msys64\ucrt64\bin;$env:PATH"
Set-Location $PSScriptRoot
& .\build\simulador.exe
