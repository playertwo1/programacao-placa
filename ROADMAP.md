# Roadmap

| Etapa | Estado | Índice |
|---|---|---|
| Assistente de voz | V0, V1 (relay bloqueado para ChatGPT; ativo para hub/ponte/agenda) e V2 concluídas; V3–V12 implementadas neste repositório e validadas pela USB/autotestes na `COM7`, aguardando testes presenciais, decisões abertas e integrações em apps externos (27/11/2026) | [docs/roadmap/ASSISTENTE-DE-VOZ.md](docs/roadmap/ASSISTENTE-DE-VOZ.md) |
| Ligação por MQTT (placa, Lumen e Segunda Mente; substitui BLE, pareamento na rede local e sala do relay) | Q1 (placa) em andamento; Q0 (broker), Q2 (Lumen) e Q3 (Segunda Mente) não iniciadas (27/11/2026) | [docs/roadmap/MQTT.md](docs/roadmap/MQTT.md) |
| Painel de uso (Claude e Codex, 5 h e semana) | U1 e U2 implementadas (`tokenserver.py`, tela `Uso` na placa e rota `/v1/usage` no Worker publicada em produção em 27/11/2026) e validadas por autoteste + USB na `COM7`, aguardando decisão de agendamento no PC e teste presencial no hotspot (27/11/2026) | [docs/roadmap/PAINEL-DE-USO.md](docs/roadmap/PAINEL-DE-USO.md) |

## Pendências presenciais para quando você voltar

### 1. Testes físicos na placa (`COM7` — microfone, alto-falante e toque real)
- **CP3 (V3 — Conversa):** fazer 10 conversas seguidas falando no microfone (botão lateral `GPIO18` e botão `Segure para falar` na tela, incluindo fala > 5 s), observar `Ouvindo` -> `Pensando` -> resposta com boca animada e registrar `python tools/harness/harness.py timings` em [V3-CONVERSA.md](docs/roadmap/assistente-de-voz/V3-CONVERSA.md).
- **CP4 (V4 — Tarefas):** dizer `"anota comprar leite"` + 2 tarefas por voz, concluir uma por voz e outra tocando em `Tarefas`, e desligar/religar a placa no cabo para confirmar persistência física.
- **CP5 (V5 — Persona e memória):** escolher/aprovar o nome oficial do personagem (`Mochi`, `Sprout`, `Peach` ou `Nimbus`), contar um fato por voz, reiniciar a placa e perguntar em seguida.
- **CP10 (V10 — Lembretes e alarme):** pedir um lembrete para daqui a 2 minutos por voz, reiniciar antes do horário e validar os 3 toques audíveis no alto-falante ES8311 + botões `Adiar 10 min` / `Concluir`.
- **Gestos na tela de descanso:** deslizar para a esquerda na tela de descanso para abrir `Uso` (Claude/Codex) e para a direita para abrir `Pareamento`, ou tocar em `SD` / relógio / rosto.

### 2. Celular e Rede Externa (Cartão microSD / V11 já validado!)
- **Portal no celular (V9.2):** abrir `Wi-Fi` -> `Celular` na placa, conectar o telefone na rede `SegundaMente-Placa` (`http://192.168.4.1`) e salvar cidade/URLs sem recompilar.
- **Hotspot / Fora de casa (CPU2 e CP9):** Worker já publicado e validado em produção em 27/11/2026 (`npx wrangler deploy` OK); iniciar `python tools/tokenserver/tokenserver.py --publish-relay` no PC e ligar a placa no roteador do celular para validar números de uso e agenda fora da rede de casa.
- **Cartão microSD (`V11` / `CP11` concluído em 27/11/2026):** backup salvo em `C:\Users\notefael\Downloads\backup-microsd-EZSD1` (`48` arquivos, `292.068.352` bytes) e cartão `EZSD1` formatado em `FAT32` (`58968 MB` livres, `mounted=1 rw=1` após reinício).

### 3. Decisões abertas e repositórios externos
- **PC (`U1.2`, `V6`, `V8.2`):** decidir se `tools/tokenserver/tokenserver.py` e `tools/lumen_bridge/bridge.py` rodam pelo Agendador de Tarefas do Windows ou embutidos no app `coucou`/`lumen`, e ativar `tools/tokenserver/hook.py` em `~/.claude/settings.json` quando desejar aprovar comandos pela placa.
- **Agenda (`V9.3`):** confirmar se o calendário definitivo é o Google Agenda e configurar a URL ICS privada (`npx wrangler secret put GCAL_ICS_URL`) no Worker.
- **Apps externos (`V6`, `V7`, `V12`):** publicados em 27/11/2026: `casaviva` (`42b3307`, endpoints REST do Home Assistant), `segundamente` (`737c7f73`, cliente BLE F16 com testes de unidade/widget; build Gradle e S25 `NOT_RUN`) e `coucou` (`1bcdfb47`, L9, por outra sessão). Falta validar o BLE no S25 com a placa e, se quiser controle real de casa, preencher `ha_url` + `ha_token` no portal da placa.
