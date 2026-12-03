# Roadmap

| Etapa | Estado | Índice |
|---|---|---|
| Refinamento do Bento | Definição e referências encerradas em 29/11/2026. Implementação e aceite na placa pendentes | [Especificação](docs/roadmap/REFINAMENTO-BENTO.md) · [Mapa e referências](docs/design/referencias/refinamento/README.md) |
| Revisão da tela Uso | Investigar falha relatada no uso real e projetar cotas por conta para Claude, Antigravity e Codex | [U3 — Revisão e múltiplas contas](docs/roadmap/PAINEL-DE-USO.md#u3--revisão-da-tela-uso-e-múltiplas-contas) |
| Assistente de voz | V0, V1 (relay bloqueado para ChatGPT; ativo para hub/ponte/agenda) e V2 concluídas; V3–V12 implementadas neste repositório e validadas pela USB/autotestes na `COM7`, aguardando testes presenciais, decisões abertas e integrações em apps externos (27/11/2026) | [docs/roadmap/ASSISTENTE-DE-VOZ.md](docs/roadmap/ASSISTENTE-DE-VOZ.md) |
| Ligação por MQTT (placa, Lumen e Segunda Mente; substitui BLE, pareamento na rede local e sala do relay) | Q0 (broker EMQX) concluída; placa, Lumen 0.7.33 e Segunda Mente 1.0.21 conectados pelo broker; Q1.8 e o aceite real de Q2/Q3 em andamento; Q4 (ponta a ponta e limpeza do caminho antigo) depois disso (28/11/2026) | [docs/roadmap/MQTT.md](docs/roadmap/MQTT.md) |
| Firmware enxuto (pendências da revisão de 27/11) | R0 e R2 concluídas; R3 com builds de teste e de uso separados (falta decidir o do dia a dia, R3.5); R4 em andamento (R4.1 e R4.3 pendentes); R1 (conferências físicas) não iniciada (28/11/2026) | [docs/roadmap/FIRMWARE.md](docs/roadmap/FIRMWARE.md) |
| Agentes e cotas no estilo VibePulse (faixa de agentes, NEEDS YOU com resposta, ritmo e histórico) | P0 concluída; P1–P4 validadas com dados fixos; P5 implementada na placa; L11.1–L11.6 publicadas no Lumen 0.7.33; falta o aceite real (CPP5) e a P6 com Claude Code e Codex de verdade (28/11/2026) | [docs/roadmap/VIBEPULSE.md](docs/roadmap/VIBEPULSE.md) |
| Painel de uso (Claude e Codex, 5 h e semana) | U1 e U2 implementadas (`tokenserver.py`, tela `Uso` na placa e rota `/v1/usage` no Worker publicada em produção em 27/11/2026) e validadas por autoteste + USB na `COM7`, aguardando decisão de agendamento no PC e teste presencial no hotspot (27/11/2026) | [docs/roadmap/PAINEL-DE-USO.md](docs/roadmap/PAINEL-DE-USO.md) |
| Dois firmwares / Triplo boot (Trabalho/Orbit, Programação/Habitat e Pokémon/TamaPoke; troca por Configurações) | Triplo boot gravado na `COM7` (`ota_0` Trabalho, `ota_1` Programação, `ota_2` TamaPoke) e validado nos 3 modos preservando `24` tarefas e `12` memórias. Trabalho atualizado com `orbit.agenda` (ações editar/alarme/concluir/adiar), Mensagens (conversa mais antiga + 3 opções + D74), Meu Dia (`+ Nova`/editar/alarme), Configurações enxutas e volta por gesto em overlays. Faltam aceites de campo (`O6`, `H5`, 5 ciclos `CPF4`, suspensão real e `Tenda_2.4G`) (02/12/2026) | [Trabalho/Orbit](docs/roadmap/ORBIT-TRABALHO.md) · [Programação/Habitat](docs/roadmap/HABITAT-PROGRAMACAO.md) · [núcleo e troca](docs/roadmap/DOIS-FIRMWARES.md) |

## Decisões de 01/12/2026
Registro: [decisões faltantes](docs/questionario/2026-12-01-decisoes-faltantes-roadmap.md).
- **Prioridade:** Dois firmwares, Orbit primeiro. A U3 entra logo após F0 e F1, antes do O1.
- **Código local:** commitar o pendente em partes e integrar com `origin/main` antes do F0.
- **R3.5 (build do dia a dia):** decidir depois que o F0 medir a RAM dos dois alvos.
- **R4.1 (imagens):** entram as aprovadas; as que faltam saem do [prompt do Codex](docs/prompts/codex-referencias-faltantes.md).
- **V9.3:** Google Agenda é o calendário definitivo; falta configurar `GCAL_ICS_URL` no Worker.
- **U1.2:** o Lumen coleta o uso sempre, sem tarefa agendada.
- **V12 (casa):** fora por enquanto.

## Pendências presenciais para quando você voltar

### 1. Testes físicos na placa (`COM7` — microfone, alto-falante e toque real)
- **CP3 (V3 — Conversa):** fazer 10 conversas seguidas falando no microfone (botão lateral `GPIO18` e botão `Segure para falar` na tela, incluindo fala > 5 s), observar `Ouvindo` -> `Pensando` -> resposta com boca animada e registrar `python tools/harness/harness.py timings` em [V3-CONVERSA.md](docs/roadmap/assistente-de-voz/V3-CONVERSA.md).
- **CP4 (V4 — Tarefas):** dizer `"anota comprar leite"` + 2 tarefas por voz, concluir uma por voz e outra tocando em `Tarefas`, e desligar/religar a placa no cabo para confirmar persistência física.
- **CP5 (V5 — Persona e memória):** o personagem é o Bento; contar um fato por voz, reiniciar a placa e perguntar em seguida.
- **CP10 (V10 — Lembretes e alarme):** pedir um lembrete para daqui a 2 minutos por voz, reiniciar antes do horário e validar os 3 toques audíveis no alto-falante ES8311 + botões `Adiar 10 min` / `Concluir`.
- **Gestos na tela de descanso:** deslizar para a esquerda abre `Uso` (Claude/Codex/Antigravity), para baixo abre `Ajustes` (com `Pareamento (QR)`); tocar no relógio abre os alarmes e no rosto, o Bento; segurar o rosto 2 s abre a conversa.
- **Som (28/11):** ouvir o volume padrão de 90% e o bipe novo e dizer se ficou bom.
- **Firmware enxuto (R1):** log de boot, RAM depois de 10 conversas, pilhas, poses do Bento e queda de energia no salvamento — roteiro em [R1](docs/roadmap/firmware/R1-CONFERENCIAS.md).

### 2. Celular e Rede Externa (Cartão microSD / V11 já validado!)
- **Portal no celular (V9.2):** abrir `Wi-Fi` -> `Celular` na placa, conectar o telefone na rede `SegundaMente-Placa` (`http://192.168.4.1`) e salvar cidade, URLs e o broker MQTT sem recompilar.
- **Fora de casa (CPU2, CP9, CPQ3 e CPP5):** com o Lumen aberto no PC, ligar a placa no roteador do celular e conferir uso, agenda, tarefas e agentes chegando pelo broker; notificação do WhatsApp na placa em ≤ 3 s com celular e placa em redes diferentes.
- **Cartão microSD (`V11` / `CP11` concluído em 27/11/2026):** backup salvo em `C:\Users\notefael\Downloads\backup-microsd-EZSD1` (`48` arquivos, `292.068.352` bytes) e cartão `EZSD1` formatado em `FAT32` (`58968 MB` livres, `mounted=1 rw=1` após reinício).

### 3. Decisões abertas e repositórios externos
- **PC (`U1.2`, `V8.2`):** o Lumen nativo (`coucou`) substitui `tokenserver.py`/`bridge.py`; para responder agentes pela placa, ligar **Integrações → Placa → "Responder agentes pela placa"** no Lumen (L11.6), que instala os hooks com consentimento.
- **Agenda (`V9.3`):** confirmar se o calendário definitivo é o Google Agenda e configurar a URL ICS privada (`npx wrangler secret put GCAL_ICS_URL`) no Worker.
- **MQTT:** broker EMQX Serverless no ar desde 28/11 (Q0, credencial única `mochi` no gerenciador de senhas). Cota grátis de 1 GB/mês: o status de agentes do Lumen precisa publicar menos (correção prevista para a 0.7.34) — roteiro em [MQTT](docs/roadmap/MQTT.md).
- **Firmware do dia a dia (`R3.5`) e imagens de referência (`R4.1`):** decidir qual build fica gravado e quais das ~30 imagens novas de `docs/design/referencias/` entram no repositório.
- **Casa (`V12`):** se quiser controle real de casa, preencher `ha_url` + `ha_token` no portal da placa (`casaviva` `42b3307` já tem os endpoints).
