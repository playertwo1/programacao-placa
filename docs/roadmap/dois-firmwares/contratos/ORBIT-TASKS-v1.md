# Contrato `orbit.tasks` v1 (Meu Dia na placa)

**Estado:** v1 e v2 implementados dos dois lados (Orbit `src/device.ts`, placa `orbit.c`). A decisão de privacidade foi tomada: **D73 (02/12/2026)** revoga "sem dado de cliente" para o Trabalho (veja o fim do arquivo).

## Rotas (no Orbit, serviço separado do painel, só na rede local)
| Rota | Uso |
|---|---|
| `GET /api/device/summary` | `orbit.summary` v1 ([contrato](ORBIT-SUMMARY-v1.md)). Grupos que o Orbit ainda não calcula (conversas, rascunhos, saúde, próximo compromisso) ficam de fora: a placa mostra "Indisponível". |
| `GET /api/device/tasks` | Tarefas do Meu Dia (este contrato). |
| `POST /api/device/tasks/:id/done` | Conclui. Idempotente. Autor `placa` na auditoria. |
| `POST /api/device/tasks/:id/snooze` | `{"preset":"tomorrow"}` ou `{"preset":"later_today","time":"HH:MM"}`. |

Autenticação: `Authorization: Bearer orbd_<64 hex>`. A credencial é criada e revogada só pela CLI do Orbit (`device create|revoke|list`); em disco fica só o hash.

## Payload de `GET /api/device/tasks` (≤ 2560 bytes)
```json
{"schema":1,"generatedAt":"...Z","timezone":"America/Sao_Paulo","day":"2026-12-02",
 "clientTasksOpen":2,
 "items":[{"id":11,"title":"Revisar pauta","dueTime":"08:30","alarmTime":null,"overdue":true,"done":false}],
 "truncated":false}
```
- `items`: até 12, **só tarefas sem cliente** (`client_id` nulo), na ordem do Meu Dia, com as concluídas hoje.
- Tarefa ligada a cliente nunca traz título: entra só em `clientTasksOpen` (contagem de abertas).
- Título cortado em 60 caracteres. Campo fora da lista recusa o payload inteiro (como no `orbit.summary`).
- O v1 continua só com tarefas sem cliente (é o padrão, porque o firmware já gravado tem leitor estrito).
- Desde a D73 o Orbit **não responde mais 403** para concluir/adiar tarefa de cliente: vale igual às próprias, com auditoria `placa`.

## v2: `GET /api/device/tasks?v=2&offset=N&limit=M`
Sem `?v=2` a resposta é o v1 acima. O leitor da placa aceita os dois formatos.
```json
{"schema":2,"generatedAt":"...Z","timezone":"America/Sao_Paulo","day":"2026-12-02",
 "total":26,"offset":0,"hasMore":true,
 "items":[{"id":11,"title":"Revisar pauta","client":"Studio Alfa","dueTime":"08:30","alarmTime":null,"overdue":true,"done":false}]}
```
- `items` inclui tarefas de clientes; `client` é opcional (ausente = tarefa própria), com até 24 caracteres. `title` até 60.
- Texto sanitizado (Latin-1 mais `– — ' ' " " • …`, sem controles, espaços colapsados, corte com `…`).
- Até 20 itens por página, `offset` máximo 200, payload ≤ 6144 bytes. A placa pede até 2 páginas (40 tarefas) e mostra "+ N no Orbit" para o resto. O leitor exige `offset` igual ao já acumulado; campo desconhecido recusa o payload.
- Fixtures: `tools/fixtures/orbit_tasks/v2-*.json` e `invalidos/`; validador `tools/fixtures/validar_orbit_summary.py --tasks`.

## Decisão D73 (Rafael, 02/12/2026)
Para o Trabalho, a regra "nenhum dado de cliente na placa / só acompanha (D7)" está revogada. Riscos aceitos: HTTP sem TLS na LAN com Bearer, e placa que pode ser vista ou perdida. Mitigações: credencial revogável, referências opacas, texto sanitizado e truncado, nada em logs, mensagem só em RAM (nunca na flash).
