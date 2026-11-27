# V10 — Lembretes e alarme

**Estado:** Implementada e validada via USB/reboot; CP10 aguardando conferência presencial de voz/som pelo usuário. **Checkpoint:** CP10. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** uma tarefa pode ter hora, há alarme com som, e a placa avisa com som e na tela quando a hora chega.

**Pré-requisito:** CP9 aprovado.

## Subfases
- [x] **V10.1** Ferramenta da IA para dar hora a uma tarefa ("me lembra às 15h de ligar para…") (D12). Evidência: `agendar_lembrete` em `firmware/main/ai.c` + `tasks_add_timed()` em `tasks_ui.c`; testado na COM7 (`ask "Me lembra daqui a 2 minutos de tomar água"` -> `!TASK 1 0 23:36 · Tomar água`).
- [x] **V10.2** Disparar o aviso na hora pela hora da internet que o firmware já tem; tocar o som e abrir a tela do lembrete. Evidência: `poll_alerts_1s()` + `VIEW_REMINDER` em `main.c` + `audio_chime()` em `audio.c`; após hard reset no meio, disparou pontualmente às 23:36 (`alert=1`) exibindo a tela de lembrete conferida via `!snap`.
- [x] **V10.3** Tocar na tela para concluir ou adiar o lembrete. Evidência: `Adiar 10 min` (`tap 130 428` -> `23:36` virou `23:46 · Tomar água`, `alert=0`) e `Concluir` (`tap 350 428` -> `pending` foi a 0, `[x]`).
- [x] **V10.4** Lembretes perdidos com a placa desligada aparecem ao ligar. Evidência: injetado lembrete passado (`23:35 · Ligar para o dentista`), reiniciado com hard reset na USB, e ao sincronizar SNTP abriu na hora mostrando `"Perdido às 23:35"` (`alert=1`, conferido via `!snap`).
- [x] **V10.5** Alarme com som, criado por voz ou pela tela, que se repete nos dias escolhidos (D31). Evidência: `firmware/main/alarms.{h,c}` (persistência NVS `"alarms"` + tela `Alarmes` aberta tocando no relógio + criação `+ Novo`) e ferramenta `configurar_alarme`; testado via `ask "Cria um alarme para 07:30 todos os dias chamado Acordar"` (`!ALARM 1 07:30 mask=0x7f en=1 Acordar`) sobrevivendo a hard reset e exibido em `!ui alarms`.

## Aceite (CP10)
- Um lembrete para daqui a 2 minutos toca na hora, com erro de no máximo 1 minuto.
- O lembrete continua marcado depois de reiniciar a placa antes da hora.
