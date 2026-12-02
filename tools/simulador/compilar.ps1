# Compila o simulador com o MSYS2 UCRT64 (veja README.md). Uso: .\compilar.ps1 [-Produto trabalho]
# Sem -Produto: firmware completo em build\. Com -Produto trabalho: main.c como o alvo trabalho, em build-trabalho\.
param([string]$Produto = "")
$ErrorActionPreference = "Stop"
$env:MSYSTEM = "UCRT64"
$caminho = (Resolve-Path $PSScriptRoot).Path
$unidade = $caminho.Substring(0, 1).ToLower()
$aqui = "/" + $unidade + $caminho.Substring(2).Replace("\", "/")
$dir = if ($Produto) { "build-$Produto" } else { "build" }
$def = if ($Produto) { "-DPRODUTO=$Produto" } else { "" }
& C:\msys64\usr\bin\bash.exe -lc "cd '$aqui' && cmake -S . -B $dir -G Ninja -DCMAKE_BUILD_TYPE=Release $def && cmake --build $dir"
if ($LASTEXITCODE -ne 0) { throw "falha ao compilar o simulador" }
