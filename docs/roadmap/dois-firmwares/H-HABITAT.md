# Bloco H — Firmware Programação / Agent Habitat

Volta ao [roadmap do Habitat/Programação](../HABITAT-PROGRAMACAO.md). Referência: `playertwo1/agent-habitat` 0.1.0 (Electron; não portar código nem Godot, só a lógica das cenas).

**O que o Habitat já tem e serve à placa:**
- 8 cenas estáveis `000`–`111` (Claude, Codex, Antigravity). Sessão parada não tira o morador de casa; ele só sai com trabalho ativo confirmado ou ação pendente. Ao terminar, comemora e volta pela porta.
- Servidor local nas portas 23433–23437 com `/habitat/snapshot`, `/habitat/event`, `/habitat/permission`, `/state` e `/question`.
- Bolha de conclusão, cartão Allow/Deny, diário de sessões e diagnóstico de ganchos.
- A placa já tem a faixa de agentes e o NEEDS YOU da etapa [VibePulse](../VIBEPULSE.md), o `historico_agentes.c` e a tela Uso.

## H1 — Uma coleta só
- H1.1 Decidido (D5): a placa lê o Habitat direto pela rede local. Hoje o servidor do Habitat só escuta em `127.0.0.1` e tem rotas que aprovam ações; não abrir esse servidor para a rede.
- H1.2 No Habitat: um acesso separado, só `GET` de um resumo do snapshot (bits de trabalho ativo, pedido de atenção, conclusões recentes), com credencial da placa, ligado só na rede privada e desligado por padrão. Testes lá; commit no repositório do Habitat.
- H1.3 Na placa: cache em `/data/cache/habitat`, "Desatualizado" e "Indisponível" como no Orbit. O que já vem pelo Lumen/MQTT (Uso, VibePulse) continua; o mesmo dado não vem por dois caminhos.
> **Andamento H1.3 (02/12/2026):** implementado em `firmware/main/habitat.c`/`habitat.h` (tarefa HTTP `GET /api/device/summary` a cada 5 s com recuo até 60 s, timeout 8 s, espera `net_connected()`, NVS namespace `"habitat"` `url`/`key` sem imprimir segredo), comandos `!habitat set URL CHAVE` e `!habitat url` em `harness.c`, campos no portal Wi-Fi (`portal.c`) e variáveis `HABITAT_SIM_URL`/`HABITAT_SIM_KEY` em `sim_main.c`. Validade usa relógio monotônico (`esp_timer_get_time`) e o cache carregado no boot (`cache-habitat`) permanece como `ORBIT_DESATUALIZADO` até chegar uma leitura ao vivo. Provado no simulador: `habitat_teste` ("tudo certo"), servidor HTTP simulado com Bearer -> `Atualizado 14:19` e gravação do cache, e reinício offline carregando `cache-habitat` -> `Desatualizado às 14:19` sem animar os moradores. Build ESP-IDF do alvo `programacao` compilou (`bento_programacao.bin` = `0x1e28c0` B). Teste na placa (`COM7`) com o `agent-habitat` real: `NOT_RUN`.
- **CPH1:** um evento real de cada agente chega à placa uma vez só (sem duplicar).

## H2 — Casa Viva
- H2.1 Artes atuais dos moradores (D6), convertidas para 480 × 480, versão básica embutida; temas maiores no microSD depois.
- H2.0 Os três moradores (Claude, Codex, Antigravity) e as 8 cenas já no MVP (D9).
- H2.2 Máquina de estados por morador: em casa → saindo → trabalhando → comemorando → voltando; luz âmbar se algum trabalha; morador na janela quando há pedido de atenção.
- H2.3 Animação leve: quadros em PSRAM, sem passar do limite de DIRAM da etapa; medir FPS e consumo.
- **CPH2:** as 8 cenas com dados sintéticos pelo harness, com captura de cada uma.

## H3 — Telas existentes
- H3.1 Toque no morador abre Agentes filtrado por ele.
- H3.2 Só visualizar e acompanhar (D7): a Casa Viva e o NEEDS YOU sinalizam; responder fica no PC.
- H3.3 Aviso de conclusão rápido ("Codex terminou") e entrada no histórico.
- H3.4 Uso (5 h e semana) mostra usado, restante e renovação; custo e tokens só quando medidos.
- **CPH3:** fluxo completo com dados sintéticos e sem regressão na VibePulse.

## H4 — Saúde
- Ganchos instalados, ligação com o PC (MQTT/LAN), hora da última atualização por fonte. Dado antigo nunca aparece como atual.
- **CPH4:** desligar Lumen e ganchos um de cada vez e ver a tela certa.

## H5 — Aceite real
- Claude Code, Codex e Antigravity reais (junto com a P6 da VibePulse), incluindo um pedido de atenção respondido.
- **CPH5:** relatório da sessão neste arquivo.

## X1 — Depois do MVP
- Troca agendada Trabalho/Programação com adiar se houver atividade ou alarme; não trocar com relógio não confiável.
- Aprovar/negar ações pela placa (aprovação remota; exige decisão de segurança própria).
- Temas da Casa Viva no microSD.
