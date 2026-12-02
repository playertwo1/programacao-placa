# Contrato `orbit.summary` v1 / v1.1 (O1)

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

## v1.1: tempo de espera das conversas (02/12/2026)

**Estado:** implementado no Orbit (D71, `orbit-pj` commit `0be7be4`) e no firmware Trabalho; compilado, ainda não gravado. `schema` continua `1`: a v1.1 só **acrescenta campos opcionais** em `conversations`. Serve à página Mensagens ("a mais antiga espera há…" e as faixas).

```json
"conversations": {"awaitingReply": 6, "oldestWaitingMin": 425, "waitingUnder1h": 2, "waiting1to4h": 1, "waitingOver4h": 3}
```

| Campo | Significado | Faixa |
|---|---|---|
| `conversations.oldestWaitingMin` | Minutos desde a última mensagem recebida da conversa sem resposta **mais antiga**. **Ausente** quando `awaitingReply` é 0. | inteiro 0 a 129600 (90 dias, a janela de varredura) |
| `conversations.waitingUnder1h` | Conversas sem resposta há menos de 60 min. | contagem 0 a 9999 |
| `conversations.waiting1to4h` | Há 60 min ou mais e menos de 240 min. | contagem |
| `conversations.waitingOver4h` | Há 240 min ou mais. | contagem |

Regras da v1.1:
1. **Agregados apenas.** A hora de cada conversa fica na memória do Orbit; nunca vai no payload, nem por conversa. Nome, telefone, JID, texto e `client_id` continuam proibidos.
2. As três faixas vêm **juntas** e **somam `awaitingReply`**. Se o Orbit não tem a hora de todas as conversas, omite as três e `oldestWaitingMin` (a placa mostra "—"). A placa recusa o payload inteiro se vierem só algumas faixas ou se a soma não fechar.
3. **Ausente não é zero**, como no v1: a placa mostra "—" nos campos ausentes. Com `awaitingReply` 0 e faixas 0, "Mais antiga esperando" mostra "Nenhuma".
4. **Compatibilidade nos dois sentidos.** Firmware v1 recusa campo desconhecido, então o Orbit só inclui os campos novos em `GET /api/device/summary?v=1.1`; sem `?v=1.1` devolve o v1 exato. O firmware v1.1 pede `?v=1.1` e também aceita um payload v1 (campos novos ausentes). Outro valor de `v` é tratado como v1.
5. Teto continua 1024 bytes (medido: 457 B na fixture `espera`, 427 B no payload real).
6. Fixtures: `espera.json`, `espera-zero.json`, `real-do-orbit-v11.json` (contagens reais, sem texto) e, em `invalidos/`, `espera-soma-errada`, `espera-faixa-faltando`, `espera-minutos-grande`, `espera-minutos-texto`. O `completo.json` v1 segue valendo (aceito sem os campos novos).

Não incluí campos extras: o conjunto acima cobre a página com a informação que os dados já permitem calcular sem expor nada.
