# R3 — Build de uso

**Estado:** R3.1–R3.4 concluídas. Decisão R3.5 pendente. **Checkpoint:** CPR3. **Índice:** [FIRMWARE](../FIRMWARE.md).

**Resultado:** uma opção de compilação gera o firmware de uso diário sem as ferramentas de teste; o build de teste (padrão) continua igual.

**Pré-requisito:** CPR0.

## Subfases
- [x] **R3.1** `Kconfig.projbuild`: opção `APP_DEV_TOOLS` (padrão `y`).
- [x] **R3.2** Com `APP_DEV_TOOLS=n` ficam fora: `harness.c` (comandos `!h`, captura de tela, toque simulado, 16 KB de pilha), o servidor HTTP falso de `hub_run_self_test` (porta 18737), os textos fixos das telas de prévia (`UI_PREVIEW_*` em `main.c`, `extras_set_preview`, `hub_agent_ui_preview`, `notif_ui_set_preview`) e o `mqtt selftest`.
- [x] **R3.3** `sdkconfig.release` (ou instrução no README) com `APP_DEV_TOOLS=n`, log em `WARN` e `CONFIG_COMPILER_OPTIMIZATION_ASSERTIONS_SILENT`; os dois builds compilam no mesmo checkout.
- [x] **R3.4** Medir os dois builds (`esp_idf_size`) e registrar a diferença.
- [ ] **R3.5** Decidir qual build fica gravado no dia a dia (o de teste é necessário para o harness).

## Compilar no mesmo checkout

A partir de `firmware/`, com o ESP-IDF 6.1.1 ativado no PowerShell.

```powershell
idf.py build size
idf.py -B build/uso '-DSDKCONFIG=build/uso/sdkconfig.local' '-DSDKCONFIG_DEFAULTS=sdkconfig;sdkconfig.release' build size
```

Na primeira configuração do diretório `build/uso`, o build de uso herda a provisão e os ajustes do `sdkconfig` local e aplica `sdkconfig.release`. O `sdkconfig` de teste continua separado. Para importar uma provisão local atualizada, use um novo diretório e um novo caminho para o `SDKCONFIG` de uso.

## Medições em 28/11/2026

DIRAM estática pelo resumo do `esp_idf_size` e tamanho de `amoled_base.bin` em bytes.

| Perfil | DIRAM | Imagem |
|---|---:|---:|
| P5, base comum anterior | 117.794 B | 1.908.832 B |
| R2, teste antes de separar os perfis | 116.914 B | 1.900.544 B |
| R3, teste | 116.914 B | 1.900.544 B |
| R3, uso | 105.327 B | 1.779.920 B |

O build de uso economizou 120.624 B de imagem frente ao build de teste da R3. Os dois ficaram dentro do teto de 117.874 B. Antes da R3, havia um único perfil.

- Teste gravado na COM7 via `app-flash`, com hash verificado. `ping` OK, `mqtt selftest` 17/17, `tasks` com 14 tarefas e `memories` com 12 memórias preservadas.
- Uso compilado sem novos avisos de compilação, com `APP_DEV_TOOLS=n`, logs em `WARN` e asserções silenciosas. Inspeção do ELF e da imagem confirma a ausência do harness, da resposta `pong`, do HTTP falso, das prévias e dos autotestes MQTT. Teste serial do perfil de uso: NOT_RUN.

## R3.5 — Recomendação

Manter o build de teste enquanto a validação na COM7 e o CPP5 dependerem do harness. Depois, o build de uso é a opção recomendada para a rotina. A escolha da imagem de uso diário é do responsável pela placa.

## Aceite (CPR3)
- Build de teste: harness e `mqtt selftest` funcionando como em CPR0.
- Build de uso: compila sem avisos novos; `!h ping` não responde; imagem menor que a do build de teste (número registrado).
