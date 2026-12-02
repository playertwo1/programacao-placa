# Compila o simulador com o MSYS2 UCRT64 (veja README.md). Uso: .\compilar.ps1
$ErrorActionPreference = "Stop"
$env:MSYSTEM = "UCRT64"
$aqui = (Resolve-Path $PSScriptRoot).Path -replace '\', '/' -replace '^([A-Za-z]):', { '/' + $_.Groups[1].Value.ToLower() }
& C:\msys64\usr\bin\bash.exe -lc "cd '$aqui' && cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build"
if ($LASTEXITCODE -ne 0) { throw "falha ao compilar o simulador" }
