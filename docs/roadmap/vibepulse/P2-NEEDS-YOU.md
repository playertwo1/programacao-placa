# P2 — NEEDS YOU em tela cheia

**Estado:** Não iniciada. **Checkpoint:** CPP2. **Índice:** [VIBEPULSE](../VIBEPULSE.md).

**Resultado:** quando o Claude Code ou o Codex para esperando você, a placa inteira vira o alerta (cor do provedor, nome do projeto, anel de contagem regressiva com o Mochi). Tocar mostra a pergunta; **Aprovar** envia a opção que o próprio agente recomendou, **Negar** recusa, **Deixar no PC** devolve ao terminal. Termina com um "Feito" curto.

**Pré-requisito:** CPP0. Lumen com a L11.2 (pedidos segurados e `POST /api/interaction/<id>`).

## Subfases
- [ ] **P2.1** `hub.c`: ler o campo `pending` do `/api/agent-status` (rede local) e guardar um pedido por vez, ignorando os vencidos (`expires_at`) e os com menos de 3 s.
- [ ] **P2.2** Tela de alerta (substitui o "Sua vez" e o painel de aprovação atuais da V8): estágios **chamar** (anel que esvazia até o fim do prazo, toque para abrir) → **decidir** (título, pergunta, botões) → **feito** (2,5 s). Sem `can_approve`, só **Deixar no PC**. Com mais opções que as mostradas: "N opções a mais no PC".
- [ ] **P2.3** Decisão assinada para a rede local: `POST /api/interaction/<id>` com `{"provider","view_sha256","verdict","ts","hmac"}`, `hmac = HMAC-SHA256(chave da sala, "v2|<provider>|<id>|<view_sha256>|<verdict>|<ts>")` (reaproveita `sm_hmac_hex`). Um envio, 2,5 s de prazo, sem nova tentativa.
- [ ] **P2.4** Botão de pânico: segurar o botão lateral 3 s nega tudo o que estiver pendente (`POST /api/panic`, assinado com `panic|deny|<ts>`).
- [ ] **P2.5** Toque sonoro curto (marimba já existente) ao surgir o alerta, respeitando o volume; repetir no máximo 3 vezes.
- [ ] **P2.6** Teste do lado da placa com dados fixos: `!h ui needs_you_question`, `needs_you_permission` e `needs_you_private`, e o `mqtt selftest` com um vetor de HMAC conferido contra o Lumen.

## Aceite (CPP2)
- Pergunta do Claude com opção recomendada: Aprovar na placa faz o Claude Code seguir com aquela opção, na mesma sessão.
- Permissão do Codex na faixa segura (ex.: `cargo test`): Aprovar libera; comando fora da faixa só mostra Deixar no PC.
- Deixar sem tocar até vencer: a pergunta aparece no terminal e nada é aprovado.
