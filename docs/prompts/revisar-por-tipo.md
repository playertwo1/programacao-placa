# Prompt: tela Revisar da placa com cor e botões por tipo

Cole este texto na sessão que está fazendo a revisão das sugestões da IA na placa.

---

No painel do Orbit (commit `287e7e4` em orbit-pj, tela `/revisar`), cada sugestão agora mostra cor e botões conforme o tipo. Faça o mesmo na tela de revisão da placa, seguindo o trabalho que já está em andamento: `src/device_review.ts` e `src/device.ts` no orbit-pj, e `trabalho_ui.c` e `orbit_json.c` no firmware.

## 1. Servidor (orbit-pj, `src/device_review.ts`)

Hoje `DeviceReviewItem` só leva `group` (agenda, opportunity ou other) e `label`. Isso não basta para a placa distinguir fato, relação, resumo e nota.

- Acrescente `category`, com o mesmo valor de `ReviewItem.category`: `agenda`, `opportunity`, `fact`, `relation`, `summary`, `obsidian`, `note` ou `client`.
- Acrescente `approveLabel`, o texto do botão principal, igual ao painel:

| category | approveLabel |
|---|---|
| agenda | `Agendar` |
| opportunity | `Criar oportunidade` (ou `Criar oport.` se não couber) |
| fact, relation | `Salvar no cliente` |
| summary | `Salvar resumo` |
| obsidian | sem botão (a placa não aprova nota Obsidian, como já está) |

- Mantenha o limite de `MAX_BYTES` e os testes em `device_review_test.ts`. Acrescente um teste que confira `category` e `approveLabel` de cada tipo.

## 2. Firmware (`trabalho_ui.c`)

- **Cor por tipo:** um ponto colorido antes do rótulo e o rótulo na mesma cor. Não use uma faixa na lateral do cartão.

| category | cor |
|---|---|
| agenda | `#FF7A45` laranja |
| opportunity | `#7EE787` verde |
| fact | `#FFC24B` amarelo |
| relation | `#B8A6FF` lilás |
| summary, obsidian, note | `#F49AC1` rosa |
| client | `#8E9197` cinza |

- **Botões:** o principal mostra `approveLabel`; rejeitar passa a se chamar `Descartar`; `Depois` continua como está. Se o `approveLabel` não couber na largura, abrevie, mas mantenha o verbo, por exemplo `Agendar` e `Salvar`.
- **Agenda sem data:** continua perguntando "Para quando?" antes de agendar. O servidor recusa follow-up sem data.
- Se a placa vier a mostrar gravações da IA já feitas (hoje só mostra pendências), use `Está certo`, `Corrigir` e `Desfazer`, e marque essas linhas como "Já gravado pela IA", para não confundir com sugestão.

## 3. Aceite

- Teste no simulador (`tools/simulador`), com um item de cada tipo no fixture, e tire uma captura da lista.
- Confira que aprovar, descartar e "depois" chamam as rotas `/api/device/review/:source/:id/(approve|reject|later)`.
- Commit só dos arquivos desta mudança, sem incluir trabalho alheio.
