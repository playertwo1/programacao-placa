# Sobe o servidor do Habblaud (porta 4747) e a ponte da placa (porta 23450), cada um num laço que o reinicia
# se cair. Quem já estiver ouvindo na porta é deixado em paz, então rodar de novo não duplica nada.
# Chamado no logon pela tarefa agendada que instalar.ps1 registra. Logs em ~/.habblaud/logs.
param([string]$Papel)

$ErrorActionPreference = 'Continue'
$hab = if ($env:HABBLAUD_DIR) { $env:HABBLAUD_DIR } else { Join-Path $HOME 'projetos\habblaud' }
$logs = Join-Path $HOME '.habblaud\logs'
New-Item -ItemType Directory -Force $logs | Out-Null

if ($Papel) {
    $node = (Get-Command node).Source
    if ($Papel -eq 'servidor') { $dir = $hab; $alvo = 'dist\server\index.js' } else { $dir = $PSScriptRoot; $alvo = 'ponte.mjs' }
    $log = Join-Path $logs "$Papel.log"
    while ($true) {
        if ((Test-Path $log) -and (Get-Item $log).Length -gt 5MB) { Move-Item -Force $log "$log.1" }
        "[$(Get-Date -Format s)] iniciando $Papel" | Add-Content $log
        Push-Location $dir
        & $node $alvo *>> $log
        Pop-Location
        "[$(Get-Date -Format s)] $Papel saiu (código $LASTEXITCODE), reiniciando em 5 s" | Add-Content $log
        Start-Sleep 5
    }
}

function Test-Ouvindo($porta) { [bool](Get-NetTCPConnection -State Listen -LocalPort $porta -ErrorAction SilentlyContinue) }

$shell = (Get-Process -Id $PID).Path
foreach ($p in @(@{ n = 'servidor'; porta = 4747 }, @{ n = 'ponte'; porta = 23450 })) {
    if (Test-Ouvindo $p.porta) { continue }
    Start-Process $shell -WindowStyle Hidden -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"", '-Papel', $p.n
    # A ponte abre o escritório assim que sobe: espera o servidor ficar no ar.
    if ($p.n -eq 'servidor') { for ($i = 0; $i -lt 60 -and -not (Test-Ouvindo 4747); $i++) { Start-Sleep 1 } }
}
