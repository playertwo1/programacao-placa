# V6 — Ponte com o Lumen

> **Atualização 27/11/2026:** o pareamento por código, a sincronização de tarefas pela rede local e a sala `/v1/bridge` do relay foram substituídos pelo MQTT ([roadmap MQTT](../MQTT.md), Q1/Q2). Continuam valendo a voz pela rede local (`/v1/voice`, agora com bearer derivado da chave da sala) e o painel de uso.

**Estado:** Em andamento (V6.1–V6.6 implementadas neste repositório e validadas em loopback na `COM7` + `--self-test`; falta integração opcional no binário nativo do Lumen e teste acústico/presencial CP6). **Checkpoint:** CP6. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** com o Lumen acessível (mesma rede ou pelo relay), a placa usa a ponte: o Lumen gera a voz e a resposta toca no alto-falante da placa, e as tarefas chegam ao Lumen (e dele ao celular). Sem o Lumen, tudo continua funcionando sozinho (D15, D16, D17, D25, D27).

**Pré-requisito:** CP5 aprovado.

## Subfases
- [x] **V6.1** Leitura das referências do Lumen (`phone_link/server.rs`, `docs/ANDROID_LINK.md`, `docs/RELAY_LINK.md`, `docs/VOICE.md`) concluída; criado o serviço ponte dedicado neste repositório em `tools/lumen_bridge/bridge.py` (`http://<PC>:8765`, stdlib Python 3.12, sem modificar o repositório externo `coucou`).
- [x] **V6.2** Pareamento por código de 6 dígitos exibido na tela `Pareamento` da placa (deslizar para a direita na tela de descanso / `hub_pair_ui_open` em `firmware/main/hub.c`) e confirmado em `/v1/pair`; chave Bearer exclusiva salva em NVS na placa e revogável na UI (`Revogar`) ou no PC (`bridge.py --revoke`). Validado em `COM7` (`pair=1` em `!hub test` e snapshot `v_pair.png`).
- [x] **V6.3** Descoberta/uso na LAN (`bridge_url` `/v1/ping`) com fallback criptografado ponta a ponta na caixa `/v1/bridge/:room` do Worker (`relay/src/index.js` + `AES-256-GCM` e `SHA-256` via PSA Crypto em `firmware/main/hub.c`) e exibição do estado da ponte (`LAN`, `Relay` ou `Sozinha`) nas telas `Uso` e `Pareamento`.
- [x] **V6.4** Rota `/v1/voice` em `tools/lumen_bridge/bridge.py` (transcrição/resposta + síntese WAV PCM16 mono `22050 Hz` via Windows SAPI com fallback PCM16) e reprodução `audio_play_pcm16()` em `firmware/main/audio.c` integrada ao fluxo de `firmware/main/ai.c`. Validado em loopback na `COM7` (`voice=1 bridge=Resposta Lumen`) e em `bridge.py --self-test`.
- [x] **V6.5** Sincronização de tarefas com `uid` estável (`esp-<hex>` em `firmware/main/tasks_ui.c`) no formato `SyncEnvelope` v1 (`POST /v1/tasks/sync`), sem duplicar ao reenviar e mantendo fila pendente (`TASK_SYNC_LUMEN`) enquanto desconectada (`dedup=1` em `!hub test`).
- [x] **V6.6** Queda limpa para o modo autônomo quando o PC/ponte está desligado ou falha no meio de uma conversa (`fb=1` em `!hub test`, `ai.c` assume transcrição/resposta direta sem travar).
- [ ] **Integração externa e teste presencial (CP6):** Pendente — embutir ou apontar o app externo `lumen` para `tools/lumen_bridge/bridge.py` e validar presencialmente a resposta falada no alto-falante físico da placa na LAN e via hotspot/relay.

## Aceite (CP6)
- Pendente — teste presencial de voz no alto-falante da placa com `bridge.py` ativo na LAN e em redes separadas após `wrangler deploy`.
- Verificado na `COM7`: com a ponte fechada, `"Anota comprar leite"` funciona autonomamente na placa (`tasks_pend=1`), e nenhum token do ChatGPT trafega nos logs.
