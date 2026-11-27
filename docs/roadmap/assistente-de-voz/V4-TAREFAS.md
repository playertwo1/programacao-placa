# V4 — Tarefas

**Estado:** Implementada e validada via USB/reboot; CP4 aguardando teste por voz presencial do usuário. **Checkpoint:** CP4. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** por voz o usuário anota, lista e conclui tarefas; elas ficam guardadas na placa e aparecem na tela de tarefas.

**Pré-requisito:** CP3 aprovado.

## Subfases
- [x] **V4.1** Ferramentas da IA: anotar, listar e concluir tarefa (D2). Evidência: `anotar_tarefa`, `listar_tarefas` e `concluir_tarefa` integradas via `/backend-api/codex/responses` (`firmware/main/ai.c`); testado na COM7 com 3 pedidos seguidos (`Comprar leite`, `Pagar conta de luz`, `Revisar relatório`) e conclusão por texto (`Conclui pagar conta de luz` -> `pending` caiu de 3 para 1).
- [x] **V4.2** Guardar as tarefas na flash da placa e manter depois de reiniciar. Evidência: persistência em NVS namespace `"tasks"`/`"list"` via `esp_timer` em `firmware/main/tasks_ui.c`; testado na COM7 com hard reset físico (`up_ms=66732` -> reboot `up_ms=9449`) mantendo as tarefas e seus estados marcados.
- [x] **V4.3** Ligar a tela de tarefas de V2.7 aos dados reais; tocar numa tarefa marca como feita. Evidência: removidas as tarefas fictícias de `firmware/main/tasks_ui.c`, UI atualiza ao vivo por `tasks_ui_refresh_if_dirty()` e `tap 240 140` marcou `Comprar leite` como feita com salvamento na NVS.
- [x] **V4.4** Confirmar por voz e na tela o que foi anotado. Evidência: tela `VIEW_TASK_ADDED` (`Anotado` + atalhos `Ver tarefas`, `Segure p/ falar`, `Fechar` em `firmware/main/main.c`) + confirmação textual validada na placa via `!snap`.

## Aceite (CP4)
- Dizer "anota comprar leite": a resposta aparece e a tarefa entra na lista, 3 vezes seguidas.
- A tarefa continua na lista depois de desligar e ligar a placa.
