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

## Agentes e cotas (etapa P, ideias do VibePulse)

Lógica adaptada do [VibePulse](https://github.com/niclasvestlund-YT/vibepulse) (MIT, © 2026 Niclas Vestlund). Quem publica é o Lumen; a placa e o celular só exibem e respondem. Tudo cifrado no envelope acima.

| Tópico | Quem publica | Retido | Conteúdo |
|---|---|---|---|
| `sm/<sala>/pc/agentes/status` | lumen | sim | snapshot v2 (abaixo), a cada mudança e no máximo 1 por segundo |
| `sm/<sala>/pc/agentes/pedido` | lumen | sim | pedido pendente mais antigo (abaixo); **payload MQTT vazio** quando não há nenhum. A placa também aceita um envelope autenticado com JSON `{}` ou `null` |
| `sm/<sala>/pc/agentes/decisao` | placa ou celular | não | `{"request_id","view_sha256","verdict":"approve"\|"deny"\|"terminal","ts"}` |
| `sm/<sala>/pc/uso` | lumen | sim | mesmos campos de `/api/tokens` + previsão e semanal do modelo mais pesado |
| `sm/<sala>/pc/max-tracker` | lumen | sim | JSON v1 do Max Tracker, quando muda (no máximo 1 a cada 5 min) |

### Histórico de turnos (v1)

O Lumen publica em `sm/<sala>/pc/agentes/historico-24h`, QoS 1, retido e cifrado no envelope da sala. O snapshot é completo dentro dos limites informados. O relógio de inatividade e a faixa de ativos continuam usando só a fonte atual.

~~~json
{"v":1,"generated_at":1800000000,"partial":false,"records":[{"id":"000000000000000000000001","provider":"claude","state":"done","ended_at":1799999900}]}
~~~

- Os tempos são segundos Unix UTC. Aceitar até 64 registros, cada um com ID opaco de 24 caracteres hexadecimais, provedor `claude` ou `codex` e estado `done`, `interrupted` ou `error`. O receptor recusa envelope de histórico maior que 10 KiB e snapshots inválidos, repetidos com conteúdo conflitante ou anteriores ao cache.
- O Lumen usa somente eventos explícitos nos logs locais e sinaliza `partial` em erro de leitura ou quando os limites truncam a janela. Publica quando mudam os dados e renova a retida no máximo a cada seis horas quando não há mudanças. Antigravity permanece em Agora enquanto não houver evento terminal verificado.
- Na placa, o envelope autenticado fica em cache local atomicamente e só abre com a chave atual da sala. Receber novamente a mesma lista não regrava a flash. A visualização usa hora local com janela móvel de 24 h, independente da hora de download.

**Snapshot de agentes (v2):** `{"v":2,"seq":N,"agents":{"claude":{"active_count":n,"jobs":[{"task_id","state","project","activity","model","effort","updated_ms"}]},"codex":{...}}}`. `state` ∈ `working`, `waiting`, `done`, `error`, `unknown`; `updated_ms` é idade em ms. Ativo = `working`, ou `waiting`/`error` com idade ≤ 120 s. No máximo 4 jobs por provedor; só o nome da pasta do projeto, nunca o caminho. A placa também aceita `"antigravity":{...}` no mesmo formato e mostra, ao lado da bateria, um número por agente com atividades: Claude em âmbar, Codex em violeta e Antigravity em verde-menta.

**Pedido pendente:** `{"request_id","provider":"claude"|"codex","kind":"question"|"permission","project","expires_at","hold_ms","view_sha256","can_approve","title","subtitle","prompt","options_total","tool"}`. Textos cortados em 96/64/64 bytes; `expires_at` em segundos Unix. Quem recebe ignora pedido vencido.

**Regras da decisão (no Lumen):**
- só vale para o `request_id` pendente, com o mesmo `view_sha256` (SHA-256 do JSON canônico da view), `ts` a ±90 s e uso único;
- `approve` só com `can_approve`; silêncio, `terminal` ou vencimento devolvem a pergunta ao terminal, **nunca aprovam**;
- `can_approve` só quando:
  - **pergunta do Claude:** uma questão, sem múltipla escolha, e uma opção marcada `(recommended)` pelo próprio agente;
  - **pergunta do Codex:** 2 ou 3 opções e exatamente uma recomendada;
  - **permissão do Codex:** a faixa de comandos seguros (leitura, testes e builds sem metacaracteres de shell).

**Previsão (em `pc/uso`):** `claudeForecastState`/`codexForecastState` ∈ `collecting`, `unavailable`, `at_reset`, `exhausts`; com `...PctAtReset`, `...PaceFactor`, `...At`, `...OffsetMin` (negativo = acaba antes do reset). Semanal do modelo mais pesado: `claudeModelWeekPct`, `claudeModelWeekResetMin`, `claudeModelWeekLabel`.

## O que fica fora do MQTT

- **Voz pelo PC** (`/v1/voice`, WAV de dezenas de KB): continua HTTP na rede local até haver motivo para mudar.
- **Relay:** a agenda continua em `/v1/agenda`. A placa suspende `/v1/usage` enquanto o MQTT for a fonte ativa.
