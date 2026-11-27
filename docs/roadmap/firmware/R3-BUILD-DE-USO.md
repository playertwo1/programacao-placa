# R3 — Build de uso

**Estado:** Não iniciada. **Checkpoint:** CPR3. **Índice:** [FIRMWARE](../FIRMWARE.md).

**Resultado:** uma opção de compilação gera o firmware de uso diário sem as ferramentas de teste; o build de teste (padrão) continua igual.

**Pré-requisito:** CPR0.

## Subfases
- [ ] **R3.1** `Kconfig.projbuild`: opção `APP_DEV_TOOLS` (padrão `y`).
- [ ] **R3.2** Com `APP_DEV_TOOLS=n` ficam fora: `harness.c` (comandos `!h`, captura de tela, toque simulado, 16 KB de pilha), o servidor HTTP falso de `hub_run_self_test` (porta 18737), os textos fixos das telas de prévia (`UI_PREVIEW_*` em `main.c`, `extras_set_preview`, `hub_agent_ui_preview`, `notif_ui_set_preview`) e o `mqtt selftest`.
- [ ] **R3.3** `sdkconfig.release` (ou instrução no README) com `APP_DEV_TOOLS=n`, log em `WARN` e `CONFIG_COMPILER_OPTIMIZATION_ASSERTIONS_SILENT`; os dois builds compilam no mesmo checkout.
- [ ] **R3.4** Medir os dois builds (`esp_idf_size`) e registrar a diferença.
- [ ] **R3.5** Decidir qual build fica gravado no dia a dia (o de teste é necessário para o harness).

## Aceite (CPR3)
- Build de teste: harness e `mqtt selftest` funcionando como em CPR0.
- Build de uso: compila sem avisos novos; `!h ping` não responde; imagem menor que a do build de teste (número registrado).
