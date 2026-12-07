# Inicia o servidor local da placa de Programacao (porta 8737 na rede local).
param(
    [string]$HostAddr = "0.0.0.0",
    [int]$Port = 8737
)
$ErrorActionPreference = "Stop"
$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
python "$scriptDir\tokenserver.py" --host $HostAddr --port $Port
