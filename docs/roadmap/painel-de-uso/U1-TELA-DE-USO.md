# U1 — Tela de uso (rede de casa)

**Estado:** Em andamento (U1.1 e U1.3–U1.6 implementadas e validadas; falta decisão U1.2 e aceite presencial CPU1). **Checkpoint:** CPU1. **Índice:** [PAINEL-DE-USO](../PAINEL-DE-USO.md).

**Resultado:** com o PC ligado na mesma rede, a placa mostra as barras de 5 h e da semana do Claude e do Codex, com o tempo até zerar, atualizadas a cada 30 s.

**Pré-requisito:** V0 do assistente de voz commitada.

## Subfases
- [x] **U1.1** Rodar o tokenserver do VibePulse no PC (Windows) e conferir `/api/tokens`. Verificar onde está o login do Claude neste PC e se o Codex responde. Evidência: `tools/tokenserver/tokenserver.py` (stdlib Python 3.12, cabeçalho MIT VibePulse preservado) validado com `--self-test` -> `SELF-TEST OK`; leitura real no PC retornou `codexSessionPct`/`codexWeekPct` válidos (`codexStale: false`) e tratou ausência/expiração local do Claude com `claudeStale: true` sem expor credenciais.
- [ ] **U1.2** Pendente — decisão do usuário: definir se `tools/tokenserver/tokenserver.py` rodará sozinho via Agendador de Tarefas do Windows (instruções prontas em `tools/tokenserver/README.md`) ou embutido dentro do Lumen.
- [x] **U1.3** Endereço do PC na placa: adotada configuração simples via `CONFIG_ASSISTANT_USAGE_URL` no menuconfig, editável em tempo de execução pelo portal HTTP (`usage_url` em `firmware/main/portal.c`) e por BLE (`firmware/main/ble_bridge.c`), persistida em NVS (`hub_cfg`).
- [x] **U1.4** Firmware: `firmware/main/hub.{h,c}` busca `/api/tokens` a cada 30 s em task dedicada com pilha na PSRAM, lê apenas campos numéricos/booleanos de 5 h e semana com `cJSON`, e trata `null` e `...Stale` (`CACHED`).
- [x] **U1.5** Tela nova (`Uso`, `480x480` AMOLED `#000000` em `hub_usage_ui_open`), aberta deslizando para a esquerda na tela de descanso (`on_idle_touch` em `firmware/main/main.c`): cartões de Claude e Codex com barras de 5 h e semana, `"zera em Xh Ym"` e traços `—` quando não há dado. Validada na `COM7` por `harness.py swipe 420 240 60 240` + `!snap`.
- [x] **U1.6** PC desligado ou tokenserver parado: a tela mostra `"Sem dados do PC"` e o restante da placa segue operando normalmente. Validada na `COM7` via `harness.py hub` (`usage=1 off=1`) e captura visual.

## Aceite (CPU1)
- Pendente — teste presencial do usuário com `tokenserver.py` rodando em segundo plano no PC para conferir visualmente os números lado a lado com Claude/Codex e a queda em até 1 min ao parar o servidor.
- Verificado: nenhum token aparece no log da placa nem no git (`build_usage_payload filter OK`).
