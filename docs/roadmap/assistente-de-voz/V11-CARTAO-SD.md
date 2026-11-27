# V11 — Cartão SD

**Estado:** Concluída em `COM7` (V11.1–V11.4 validadas com o cartão físico `EZSD1` formatado em `FAT32`, backup prévio salvo em `Downloads`, leitura/escrita e reinício comprovados em 27/11/2026). **Checkpoint:** CP11. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** o assistente usa o cartão SD em `FAT32` para espelhar dados persistentes e histórico em `/sdcard/assistente/`, mantendo a flash (NVS) sincronizada e funcionando normalmente caso o cartão seja removido.

**Pré-requisito:** CP10 aprovado.

## Subfases
- [x] **V11.1** Escopo definido (espelho de `tasks.json`, `memory.json`, `alarms.json` e `conversas.jsonl`) e formatação em `FAT32` autorizada após backup integral dos `48` arquivos originais (`292.068.352` bytes) em `C:\Users\notefael\Downloads\backup-microsd-EZSD1`.
- [x] **V11.2** Ligação do slot SD verificada (`BSP_SD_CLK=GPIO2`, `BSP_SD_CMD=GPIO1`, `BSP_SD_D0=GPIO3`), montagem segura sem formatação automática no boot (`format_if_mount_failed=false`), detecção somente-leitura para cartões não montados (`SD !`) e formatação opcional protegida por confirmação (`Segure 2 s · Formatar FAT32` ou `harness.py sd format`), além de nomes longos (`CONFIG_FATFS_LFN_HEAP=y`).
- [x] **V11.3** Espelhamento atômico (`*.tmp` -> `rename`) em `/sdcard/assistente/` integrado a `tasks_ui.c`, `memory.c`, `alarms.c` e `ai.c`, validado na `COM7` com leitura/escrita (`rw=1`) e persistência após reinício físico (`tasks total=1 pending=1`).
- [x] **V11.4** Indicador clicável na barra superior (`SD` / `SD !` / `Sem SD` em `firmware/main/main.c`) abrindo a tela informativa `Cartão SD` (`sdcard_ui_open`), validada via `!snap` com `EZSD1 · 57.6 GB (FAT32)` / `58968 MB livres de 58968 MB`.

## Aceite (CP11)
- Verificado na `COM7`: `OK sd present=1 mounted=1 fs=FAT32 name=EZSD1 cap_mb=58983 rw=1 total_mb=58968 free_mb=58968 free_int=79795 min_int=40408` após reinício físico e tarefa `"Testar cartão"` preservada.
