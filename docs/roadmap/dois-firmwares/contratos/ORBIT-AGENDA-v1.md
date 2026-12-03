# Contrato `orbit.agenda` v1 (Agenda do dia na placa)

**Estado:** implementado nos dois lados (Orbit `src/device.ts`, placa `orbit.c`/`trabalho_ui.c`). Base: decisão de Rafael em 02/12/2026 (A + B: eventos do Google Agenda do dia + follow-ups/retornos agendados para hoje, sobre a D73).

## Rotas (Bearer `orbd_...`, só na LAN)
- `GET /api/device/agenda` — lista unificada dos compromissos e retornos de hoje (`≤ 4096` bytes).
- Ações para follow-ups (`kind: "followup"`, `id` inteiro):
  - `POST /api/device/tasks/:id/done`
  - `POST /api/device/tasks/:id/snooze` (`{"preset":"later_today"|"tomorrow","time":"HH:MM"}`)
  - `POST /api/device/tasks/:id/edit` (`{"title"?, "time"?, "dueOn"?, "alarmTime"?}`)
- Ações para eventos do Google Agenda (`kind: "calendar"`, `id` string):
  - `POST /api/device/agenda/calendar/:id/done`
  - `POST /api/device/agenda/calendar/:id/snooze`
  - `POST /api/device/agenda/calendar/:id/edit` (`{"title"?, "time"?, "dueOn"?}`)

## Payload
```json
{
  "schema": 1,
  "generatedAt": "2026-12-02T22:30:00Z",
  "timezone": "America/Sao_Paulo",
  "day": "2026-12-02",
  "calendarOk": true,
  "total": 3,
  "items": [
    {"kind": "calendar", "id": "ev-1", "title": "Alinhamento", "time": "14:30", "allDay": false},
    {"kind": "calendar", "id": "ev-2", "title": "Prazo contrato", "time": null, "allDay": true},
    {"kind": "followup", "id": 12, "title": "Retornar ligação", "client": "Studio Alfa", "time": null, "allDay": false, "alarmTime": "15:00"}
  ],
  "truncated": false
}
```

Regras:
1. **Fontes combinadas (sem duplicar):**
   - `calendar`: eventos do Google Agenda do dia local (`day`), incluindo eventos de dia inteiro (`time: null`, `allDay: true`) e eventos anteriores ao horário atual. Eventos que o próprio Orbit criou no Google Agenda (`Follow-up #<id> do Orbit`) ficam de fora desta fonte para não duplicar o item que já vem de `follow_ups`.
   - `followup`: follow-ups abertos com `dueOn === day` (com ou sem horário, com `client` opcional até 24 caracteres).
2. **Ordenação:** itens com horário (`time: "HH:MM"`) vêm primeiro em ordem cronológica crescente (`calendar` antes de `followup` no mesmo minuto), seguidos pelos itens sem horário (eventos de dia inteiro antes de follow-ups sem horário).
3. **Limites e sanitização:** `items` até 20, `title` até 60 caracteres e `client` até 24 caracteres (ambos sanitizados por `textoParaPlaca`), payload total `≤ 4096` bytes UTF-8 (`truncated: true` se couber menos que `total`).
4. **Falha parcial do Google Agenda:** quando o Google Agenda não está conectado ou falha na consulta, `calendarOk` vem `false` e `items` ainda traz os follow-ups de hoje do Orbit.
5. **Leitor estrito na placa:** campo desconhecido fora da allowlist recusa o payload inteiro.

Fixtures: `tools/fixtures/orbit_agenda/` (válidas e `invalidos/`); validador `tools/fixtures/validar_orbit_summary.py --agenda`.
