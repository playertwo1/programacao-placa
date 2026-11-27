# Protocolo MQTT — placa, Lumen e Segunda Mente

Contrato único entre os três aparelhos. Substitui o BLE (placa ↔ Segunda Mente), o pareamento e a sincronização pela rede local (placa ↔ Lumen) e a sala `/v1/bridge/<sala>` do relay.

## Servidor (broker)

- MQTT 3.1.1 com TLS: `mqtts://<host>:8883` (ex.: HiveMQ Cloud ou EMQX Serverless, plano grátis).
- Uma credencial (usuário/senha) por aparelho, criada no painel do broker. Se o plano só permitir uma, as três podem usar a mesma.
- O broker vê os nomes dos tópicos, mas nunca o conteúdo: tudo o que não é presença vai cifrado (abaixo).

## Sala e chave

- **Sala**: 12 caracteres `[a-z0-9]`, sorteada pela placa no primeiro uso. Todos os tópicos começam com `sm/<sala>/`.
- **Chave da sala**: 32 bytes aleatórios em hex (64 caracteres), sorteada pela placa. Chave AES = SHA-256 do texto hex.
- **Pareamento**: a placa mostra um QR (tela Pareamento) com o JSON

```json
{"t":"sm-mqtt","v":1,"uri":"mqtts://host:8883","u":"usuario","p":"senha","sala":"abc123def456","k":"<64 hex>"}
```

O app lê o QR; no Lumen o mesmo texto é colado na tela de ajustes. Trocar a chave na placa ("Revogar") invalida todos os aparelhos.

## Envelope cifrado

Todo payload cifrado é o JSON:

```json
{"v":1,"from":"placa","iv":"<base64 12 bytes>","ct":"<base64>","tag":"<base64 16 bytes>"}
```

AES-256-GCM com AAD = texto do campo `from` (UTF-8). `from` ∈ `placa`, `lumen`, `celular`. Quem recebe uma mensagem com o próprio `from` ignora.

## Tópicos

| Tópico | Quem publica | Retido | QoS | Conteúdo (texto claro dentro do envelope) |
|---|---|---|---|---|
| `sm/<sala>/presenca/<aparelho>` | cada aparelho | sim | 1 | **sem cifra**: `1` ao conectar; `0` pelo LWT |
| `sm/<sala>/tarefas/<entity_id>` | todos | sim | 1 | `SyncEnvelope` v1 (abaixo); **payload vazio = tarefa apagada** |
| `sm/<sala>/notif` | celular | não | 1 | `{"app","title","body","silent"}` |
| `sm/<sala>/pc/midia` | placa | não | 1 | `{"action":"play_pause"\|"next"\|"prev"\|"vol_up"\|"vol_down"}` |
| `sm/<sala>/pc/midia/estado` | lumen | sim | 1 | `{"playing":bool,"title","artist"}` |
| `sm/<sala>/pc/uso` | lumen | sim | 1 | fase futura: cotas Claude/Codex (hoje HTTP + relay `/v1/usage`) |
| `sm/<sala>/pc/agentes` | lumen | sim | 1 | fase futura: pedidos de aprovação pendentes |
| `sm/<sala>/pc/agentes/decisao` | placa | não | 1 | fase futura: `{"id","decision":"allow"\|"deny"}` |

### Formato da tarefa (`SyncEnvelope` v1)

O mesmo contrato que o Segunda Mente já usa com o Lumen (`lib/data/services/todo_sync_service.dart`) e que a placa já gera em `tasks_collect_sync_json`:

```json
{"contract_version":1,"entity_type":"todo","entity_id":"esp-1a2b3c","origin_role":"esp32",
 "updated_at":1764240000,"new_version":3,
 "payload":{"id":"esp-1a2b3c","text":"Comprar leite","done":false,"due_ts":1764280800}}
```

`origin_role` ∈ `esp32`, `lumen`, `mobile`. Campos extras do app (`mutation_id`, `device_id`, `base_version`) podem vir e quem não usa ignora.

### Regras das tarefas

- Um tópico retido por tarefa: quem conecta assina `sm/<sala>/tarefas/+` e recebe o estado completo.
- Conflito: vence o maior `updated_at` (segundos Unix, relógio do aparelho que alterou). Empate: mantém o local.
- `updated_at` muda só quando o conteúdo muda (texto, feito, horário) — nunca no reenvio.
- Apagar = publicar payload vazio retido no tópico da tarefa (o broker remove a retenção).
- Um aparelho que já publicou ou recebeu uma tarefa e, ao reconectar, não recebe retida dela, trata como apagada em outro aparelho. Trava: se nenhuma retida chegar, ou se sumiria mais da metade da lista (e mais de 3), não apaga nada e republica (o broker provavelmente perdeu as retidas).
- Limite da placa: 32 tarefas; acima disso a placa ignora as mais antigas concluídas.

## O que fica fora do MQTT

- **Voz pelo PC** (`/v1/voice`, WAV de dezenas de KB): continua HTTP na rede local até haver motivo para mudar.
- **Agenda e uso pelo relay** (`/v1/agenda`, `/v1/usage`): continuam no Worker até as fases futuras acima.
