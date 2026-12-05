# Registra (ou, com -Remover, apaga) a tarefa agendada que roda iniciar.ps1 no logon deste usuário.
param([switch]$Remover)

$nome = 'Habblaud ponte da placa'
if ($Remover) {
    Unregister-ScheduledTask -TaskName $nome -Confirm:$false
    return
}
$shell = (Get-Process -Id $PID).Path
$acao = New-ScheduledTaskAction -Execute $shell -Argument "-NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass -File `"$PSScriptRoot\iniciar.ps1`""
$gatilho = New-ScheduledTaskTrigger -AtLogOn -User "$env:USERDOMAIN\$env:USERNAME"
$config = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -StartWhenAvailable -ExecutionTimeLimit ([TimeSpan]::Zero)
Register-ScheduledTask -TaskName $nome -Action $acao -Trigger $gatilho -Settings $config -Description 'Servidor do Habblaud e ponte que manda a sala para a placa ESP32 (produto Programação).' -Force | Out-Null
"Tarefa '$nome' registrada."
