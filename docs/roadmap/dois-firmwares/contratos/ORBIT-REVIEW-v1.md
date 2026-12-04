# orbit.review v1 — sugestões da IA para revisar na placa

Servidor: `orbit-pj/src/device_review.ts`. Firmware: `orbit_revisao_ler` (orbit_json.c), página Revisar
(trabalho_revisar.c). Fixtures: `tools/fixtures/orbit_review/`.

## GET /api/device/review

Bearer da placa. ETag/304 como as demais rotas. Até 8 itens por grupo, sem os adiados pela placa.

```json
{"schema":1,"generatedAt":"2026-12-03T15:00:00Z","total":100,
 "counts":{"agenda":37,"opportunity":63,"other":0},
 "items":[{"source":"suggestion","id":858,"group":"agenda","category":"agenda","label":"Retorno","approveLabel":"Agendar",
           "title":"…","client":"…","detail":"…","confidence":97,"dueOn":"2026-12-05",
           "canApprove":true,"canReject":true}],
 "truncated":true}
```

- `group`: `agenda` | `opportunity` | `other`. `confidence`: 0–100. `dueOn` só em retorno com data da IA.
- `category`: sempre presente (`agenda`, `opportunity`, `fact`, `relation`, `summary`, `obsidian`, `note`, `client`). `approveLabel` (texto do botão principal, opcional): agenda→"Agendar", opportunity→"Criar oport.", fact/relation→"Salvar no cliente", summary→"Salvar resumo", note→"Salvar"; ausente em obsidian/client e sempre que `canApprove` é falso.
- `canApprove`/`canReject` falsos: a placa só oferece "Depois" (fatos e relações seguem só no PC/CLI).
- Leitor estrito: campo fora da lista recusa o payload inteiro. Texto só na RAM (nunca flash/log).

## POST /api/device/review/{source}/{id}/{approve|reject|later}

- Corpo `{}` ou, para aprovar retorno, `{"dueOn":"AAAA-MM-DD"|"today"|"tomorrow"}` (obrigatório se a IA não deu data;
  a placa pergunta "Para quando?").
- Ator registrado: `placa` (humano, credencial própria — mesmo raciocínio da D74).
- `later` não muda a sugestão: grava auditoria `review.device_later` e ela deixa de vir para a placa, mas continua
  pendente no painel/celular.
- 200 `{ok:true}`; 409 `{gone:true}` se já foi revisada; 400 em origem/corpo inválido.

## Agenda v2 (mesma mudança)

`GET /api/device/agenda?v=2` → `schema: 2`, hoje + retornos atrasados + próximos 7 dias. Itens de outro dia
trazem `on` (AAAA-MM-DD) e, se atrasados, `overdue:true`. Sem `?v=2` o contrato v1 continua idêntico.
Na placa só itens de hoje viram alarme e entram no "próximo" da página Hoje.
