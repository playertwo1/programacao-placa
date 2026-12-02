# Contrato `orbit.summary` v1 (O1)

**Estado:** proposta para aprovação do Rafael (CPO1). Nada implementado no Orbit nem na placa.
Volta ao [bloco O](../O-ORBIT.md). Fixture: [`tools/fixtures/orbit_summary/`](../../../../tools/fixtures/orbit_summary/). Validador: `python tools/fixtures/validar_orbit_summary.py`.

## Origem e reconciliação

Existem dois planos do lado Orbit (`orbit-pj`: `docs/features/PLANO-BENTO-ORBIT.md` e `docs/roadmap/BENTO-TRABALHO.md`) com rotas e nomes diferentes (`GET /v1/orbit/summary` e `GET /bento/v1/trabalho`) e um recorte menor que o desta etapa. Este contrato é o superconjunto: mantém os nomes dos campos de retorno do plano do Orbit (`schema`, `generatedAt`, `timezone`, `pendingToday`, `overdue`, `nextTimedReturnAt`) e acrescenta o que o O1.1 pede. A rota continua `GET /api/device/summary` (O2.2). **O Orbit decide o nome final da rota** na decisão registrada lá (O2.1); o contrato abaixo não depende dela.

## Formato

```json
{
  "schema": 1,
  "generatedAt": "2026-12-02T17:42:00Z",
  "timezone": "America/Sao_Paulo",
  "followups": {"pendingToday": 2, "overdue": 1, "nextTimedReturnAt": "2026-12-02T18:00:00Z"},
  "conversations": {"awaitingReply": 3},
  "drafts": {"awaitingApproval": 1},
  "radar": {"critical": 1, "warning": 4, "watch": 7},
  "nextAppointmentAt": "2026-12-02T19:30:00Z",
  "health": {"automationsFailed": 0, "scheduledSendsFailed": 0}
}
```

| Campo | Significado | Fonte no Orbit |
|---|---|---|
| `schema` | Sempre `1`. Outro valor: a placa recusa. | — |
| `generatedAt` | Instante da leitura, UTC com `Z`. A placa usa para "Desatualizado às HH:MM". | relógio do notebook |
| `timezone` | Nome IANA, só para formatar horas. | configuração do Orbit |
| `followups.pendingToday` | Retornos de hoje ainda abertos, inclusive sem hora. Não inclui atrasados. | `todayData` |
| `followups.overdue` | Retornos abertos de dias anteriores. | `todayData` |
| `followups.nextTimedReturnAt` | Próximo retorno de hoje com hora e ainda por vencer; `null` se não houver. | `todayData` |
| `conversations.awaitingReply` | Conversas sem resposta (`needs_reply`). | `src/push.ts` |
| `drafts.awaitingApproval` | Rascunhos aguardando (`pending_draft`). | `src/push.ts` |
| `radar.critical/warning/watch` | Contagens da carteira. | `src/radar.ts` |
| `nextAppointmentAt` | Hora do próximo compromisso; `null` se não houver. **Sem título**. | agenda |
| `health.automationsFailed` | Automações que falharam (`automation_failed`). | `src/push.ts` |
| `health.scheduledSendsFailed` | Envios agendados que falharam (`scheduled_send_failed`). | `src/push.ts` |

## Regras

1. **Só os campos da lista.** Qualquer campo a mais (nome, ID, telefone, mensagem, empresa, valor, URL) faz a placa recusar o payload inteiro. É a garantia de privacidade (D68 do Orbit).
2. **Contagens:** inteiros de 0 a 9999. Texto, negativo, fracionário ou maior é inválido.
3. **Ausente não é zero.** Um grupo ou campo que o Orbit não conseguiu calcular **não vai no payload** (ou vai `null` nos horários). A placa mostra "Indisponível" nele. Zero só quando o Orbit calculou e deu zero. Falha real nunca vira contador zerado.
4. **Horários:** ISO 8601 em UTC com `Z`. A placa converte com o `timezone`. O dia de negócio é calculado pelo Orbit.
5. **Tamanho:** no máximo 1024 bytes.
6. **Atualidade:** a placa guarda o último resumo válido com a hora. Passado o limite, mostra "Desatualizado às HH:MM". Limite inicial proposto: 5 minutos (os planos do Orbit citam 2 a 5), ajustável no piloto. Sem resumo nunca recebido: "Indisponível".
7. **Credencial:** a placa envia o `Authorization: Bearer` de leitura (O2). A resposta não repete a credencial.

## Para aprovar (CPO1)

- Nomes em inglês camelCase, como no plano do Orbit.
- `nextAppointmentAt` sem rótulo: a placa escreve "Compromisso às HH:MM". Reduz um campo de texto livre.
- Limite de "Desatualizado" em 5 minutos.
