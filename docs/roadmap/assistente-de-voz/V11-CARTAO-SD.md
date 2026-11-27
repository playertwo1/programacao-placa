# V11 — Cartão SD

**Estado:** Em andamento (V11.2, V11.3 e V11.4 implementadas e validadas na `COM7`; falta decisão do usuário V11.1 e teste presencial com cartão microSD em FAT32 para CP11). **Checkpoint:** CP11. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** o assistente usa o cartão SD para espelhar dados persistentes e histórico, sem perder o que já estava na flash (NVS) e sem formatar o cartão sem permissão.

**Pré-requisito:** CP10 aprovado.

## Subfases
- [ ] **V11.1** Pendente — decisão do usuário: confirmar se o escopo espelhado (tarefas, memórias, alarmes e log de conversas) é o definitivo e autorizar eventual formatação em `FAT32` do cartão físico caso esteja em `exFAT`.
- [x] **V11.2** Ligação do slot SD verificada (`BSP_SD_CLK=GPIO2`, `BSP_SD_CMD=GPIO1`, `BSP_SD_D0=GPIO3`) e montagem segura `bsp_sdcard_mount()` com `format_if_mount_failed=false` e suporte a nomes longos (`CONFIG_FATFS_LFN_HEAP=y` em `firmware/sdkconfig.defaults`).
- [x] **V11.3** Espelhamento atômico (`*.tmp` -> `rename`) em `/sdcard/assistente/` implementado em `firmware/main/sdcard_store.{h,c}` e integrado a `tasks_ui.c`, `memory.c`, `alarms.c` e `ai.c` (`tasks.json`, `memory.json`, `alarms.json` e `conversas.jsonl`), com fallback transparente para a NVS interna quando o cartão está ausente ou não montado.
- [x] **V11.4** Indicador `SD` / `Sem SD` clicável na barra superior da tela de descanso (`firmware/main/main.c`) abrindo a tela informativa `Cartão SD` / `Sem cartão SD` (`sdcard_ui_open`), validada na `COM7` via captura visual `v_sd_info.png`.

## Aceite (CP11)
- Verificado na `COM7`: sem cartão montado, o assistente opera normalmente pela NVS e explica o estado na tela `Sem cartão SD` sem tentar formatar nada.
- Pendente — teste presencial com cartão microSD formatado em `FAT32` inserido na placa e reinício físico.
