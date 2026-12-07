# Compila o simulador Programação (Clawd) com o MSYS2 UCRT64 (veja README.md).
param([string]$Produto = "programacao")
$ErrorActionPreference = "Stop"
$env:MSYSTEM = "UCRT64"
$caminho = (Resolve-Path $PSScriptRoot).Path
$unidade = $caminho.Substring(0, 1).ToLower()
$aqui = "/" + $unidade + $caminho.Substring(2).Replace("\", "/")
$dir = if ($Produto) { "build-$Produto" } else { "build-programacao" }
& C:\msys64\usr\bin\bash.exe -lc "cd '$aqui' && cmake -S . -B $dir -G Ninja -DCMAKE_BUILD_TYPE=Release -DPRODUTO=programacao && cmake --build $dir"
if ($LASTEXITCODE -ne 0) { throw "falha ao compilar o simulador" }
