# P2 — NEEDS YOU em tela cheia

**Estado:** Implementada com dados fixos. CPP2 real: NOT_RUN (L11.2). **Checkpoint:** CPP2. **Índice:** [VIBEPULSE](../VIBEPULSE.md).

**Resultado:** quando o Claude Code ou o Codex para esperando você, a placa inteira vira o alerta (cor do provedor, nome do projeto, anel de contagem regressiva com o Mochi). Tocar mostra a pergunta; **Aprovar** envia a opção que o próprio agente recomendou, **Negar** recusa, **Deixar no PC** devolve ao terminal. Termina com um "Feito" curto.

**Pré-requisito:** CPP0. Lumen com a L11.2 (pedidos segurados e `POST /api/interaction/<id>`).

## Subfases
- [x] **P2.1** `hub.c`: ler o campo `pending` do `/api/agent-status` (rede local) e guardar um pedido por vez, ignorando os vencidos (`expires_at`) e os com menos de 3 s. Leitura de `pending` e filtro pelo prazo em `hub.c`; integração real na L11.2.
- [x] **P2.2** Tela de alerta (substitui o "Sua vez" e o painel de aprovação atuais da V8): estágios **chamar** (anel que esvazia até o fim do prazo, toque para abrir) → **decidir** (título, pergunta, botões) → **feito** (2,5 s). Sem `can_approve`, só **Deixar no PC**. Com mais opções que as mostradas: "N opções a mais no PC". Harness `ui`, `tap` e `snap`: [chamar](capturas/p2-chamar.png), [pergunta](capturas/p2-question.png), [permissão](capturas/p2-permission.png), [privado](capturas/p2-private.png) e [feito](capturas/p2-feito.png).
- [x] **P2.3** Decisão assinada para a rede local: `POST /api/interaction/<id>` com `{"provider","view_sha256","verdict","ts","hmac"}`, `hmac = HMAC-SHA256(chave da sala, "v2|<provider>|<id>|<view_sha256>|<verdict>|<ts>")` (reaproveita `sm_hmac_hex`). Um envio, 2,5 s de prazo, sem nova tentativa. `mqtt selftest`: `OK hmac pedido`. O fixture simula a confirmação local; o POST real depende da L11.2.
- [x] **P2.4** Botão de pânico: segurar o botão lateral 3 s nega tudo o que estiver pendente (`POST /api/panic`, assinado com `panic|deny|<ts>`). GPIO18 com limiar de 3 s na presença de pedido; `mqtt selftest`: `OK hmac panico`. Acionamento físico e POST real: NOT_RUN.
- [x] **P2.5** Toque sonoro curto (marimba já existente) ao surgir o alerta, respeitando o volume; repetir no máximo 3 vezes. `audio_chime()` na chegada e a cada 8 s enquanto chama, limitado a três chamadas. Audição física: NOT_RUN.
- [x] **P2.6** Teste do lado da placa com dados fixos: `!h ui needs_you_question`, `needs_you_permission` e `needs_you_private`, e o `mqtt selftest` com um vetor de HMAC conferido contra o Lumen. COM7: os três modos retornaram OK, 5 PNGs de 480×480 e `mqtt selftest` 9/9.

## Evidência da placa

- Build ESP-IDF 6.1.1 e flash COM7 a 921600 concluídos.
- DIRAM: 117.906 B, 32 B acima da referência de 117.874 B. O alerta mantém estado de envio e controles de UI internos; os pedidos e os textos ficam na PSRAM.
- `ping`, `tasks` e `memories` no COM7 antes e depois: 14 tarefas e 12 memórias.

## Aceite (CPP2)
- Pergunta do Claude com opção recomendada: Aprovar na placa faz o Claude Code seguir com aquela opção, na mesma sessão.
- Permissão do Codex na faixa segura (ex.: `cargo test`): Aprovar libera; comando fora da faixa só mostra Deixar no PC.
- Deixar sem tocar até vencer: a pergunta aparece no terminal e nada é aprovado.
