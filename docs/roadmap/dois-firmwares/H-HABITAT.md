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
> **Andamento H1.3 (02/12/2026):** implementado em `firmware/main/habitat.c`/`habitat.h` (tarefa HTTP `GET /api/device/summary` a cada 5 s com recuo até 60 s, timeout 8 s, espera `net_connected()`, normalização de URL com ou sem `/api/device/summary` e barra final, NVS namespace `"habitat"` `url`/`key` sem imprimir segredo), comandos `!habitat set URL CHAVE` e `!habitat url` em `harness.c`, campos no portal Wi-Fi (`portal.c`) e variáveis `HABITAT_SIM_URL`/`HABITAT_SIM_KEY` em `sim_main.c`. Validade usa relógio monotônico (`esp_timer_get_time`) e o cache carregado no boot (`cache-habitat`) permanece como `ORBIT_DESATUALIZADO` até chegar uma leitura ao vivo. Provado no simulador: `habitat_teste` ("tudo certo"), servidor HTTP simulado com Bearer, reinício offline carregando `cache-habitat`, **e conexão ao vivo com o serviço real `agent-habitat` na rede local (`192.168.18.43:23440`)** -> `HTTP 200`, cena `111` (Claude, Codex e Antigravity ativos), `Saúde` exibindo `Ganchos · Indisponível` por ausência do campo e segredo ausente dos logs. Build ESP-IDF do alvo `programacao` recompilado (`bento_programacao.bin` = `2.305.888` B / `26,70%` livre em `3 MiB`, DIRAM `138.194` B). Teste na placa física (`COM7`) com o `agent-habitat` real: `NOT_RUN`.
- **CPH1:** um evento real de cada agente chega à placa uma vez só (sem duplicar).

## H2 — Casa Viva
- H2.1 Artes atuais dos moradores (D6), convertidas para 480 × 480, versão básica embutida; temas maiores no microSD depois.
- H2.0 Os três moradores (Claude, Codex, Antigravity) e as 8 cenas já no MVP (D9).
- H2.2 Máquina de estados por morador: em casa → saindo → trabalhando → comemorando → voltando; luz âmbar se algum trabalha; morador na janela quando há pedido de atenção.
- H2.3 Animação leve: quadros em PSRAM, sem passar do limite de DIRAM da etapa; medir FPS e consumo.
> **Andamento H2.1–H2.3 (02/12/2026):** artes originais do `agent-habitat` convertidas por `tools/habitat_assets/converter.py` para `casa_artes_dados.c`/`h` (`221 sprites unicos, blob=280565 bytes` = `274.0 KiB` em I8+zlib): todos os 4 temas (`cozy-cottage-v2`, `cozy-cottage`, `japanese-garden`, `fantasy-village`), `done-sign`/`done-icons`/`lampiao`/`vaso`, ajudantes por provedor e todos os clipes de `clawd`, `cloudling` e `atom`. Compositor `casa_artes.c` renderiza `480x288` (`1.5x` nearest-neighbor) RGB565 em PSRAM com fundo em cache (`s_bg`), ordenação por `y`, plaquinha animada `done-sign` com ícone do provedor ao lado da estação (`habitat-done-signs.js`) e economia em repouso (`casa_ui.c` entra em `0 FPS` quando a cena `000` está parada e suspende redesenho quando oculta fora de `NAV_DESCANSO`). Paleta do `docs/DESIGN.md` (`#24232A`, `#302638`, `#F6EADB`, `#FFC45C`, `#000000`) aplicada de ponta a ponta em `ui_common.h`, `nav.c`, `casa_ui.c`, `hub.c`, `settings_ui.c`, `tasks_ui.c` (removendo dica de voz em `Tarefas`) e `produto_ganchos.c`, com seletor `Tema da Casa` em `Configurações`. Provado no simulador `-Produto programacao` pela suíte `tools/simulador/testar_programacao.py` (e `--live`): `habitat_teste` ("tudo certo" incluindo `dedup_60s`), `orbit_teste` no simulador padrão, servidor HTTP `/api/device/summary` (`200`, `401`, `503`), `casa_bench` (`fps=18331.8` sintético), botão lateral sem voz (D7), ajudantes (`helpers`), `done-sign`, prioridade `NEEDS YOU` Lumen MQTT vs Habitat + balão `[ ! ]`, `Saúde` com ganchos parciais, toques reais e conexão ao vivo contra `agent-habitat` (`192.168.18.43:23440`). Build real ESP-IDF `programacao`: `bento_programacao.bin` = `2.307.168` B (`0x233460`, **26,66% de folga** / `838.560` B livres em `3 MiB`), DIRAM estática = `138.594` B (`40,55%`, `203.166` B livres), `External RAM .bss` = `343.072` B. Medição de FPS e inspeção na placa (`COM7`): `NOT_RUN`.
- **CPH2:** as 8 cenas com dados sintéticos pelo harness, com captura de cada uma.

## H3 — Telas existentes
- H3.1 Toque no morador abre Agentes filtrado por ele.
- H3.2 Só visualizar e acompanhar (D7): a Casa Viva e o NEEDS YOU sinalizam; responder fica no PC.
- H3.3 Aviso de conclusão rápido ("Codex terminou") e entrada no histórico.
- H3.4 Uso (5 h e semana) mostra usado, restante e renovação; custo e tokens só quando medidos.
> **Andamento H3 (02/12/2026):** `CONFIG_APP_PROGRAMACAO` em `Kconfig.projbuild` / `sdkconfig.programacao` desliga a conversa por voz (`ai_start` e `begin_hold_talk` desativados; mantidos apenas bipes/alertas) e embute a Casa Viva na tela inicial (`NAV_DESCANSO` com cabeçalho compacto, status clicável, moradores clicáveis, faixa de prévia de Uso clicável para `NAV_USO` e 6 pontos da faixa). Toque no morador abre `Agentes` filtrado por provedor (`hub_agentes_ui_open_filtrado`) com opção "Ver todos os agentes". Pedido de atenção (`attention`) vindo do `habitat.summary` abre tela só leitura `hub_needs_you_habitat` ("Responda direto no computador", D7), mantendo o fluxo interativo do Lumen MQTT quando `hub_pedido_pendente()` estiver ativo. Transição `working: true -> false` exibe o aviso "X terminou" e registra em `historico_agentes.c` (`hist_ag_registrar_habitat`) com deduplicação de 60 s contra o MQTT. Provado no simulador `-Produto programacao` com capturas da tela inicial, Claude trabalhando, `Agentes` filtrado (`Claude`), "Claude terminou", `Encerradas recentemente` ("Sessão no PC · Concluído"), `NEEDS YOU` do Habitat e `Uso` sem regressão, além de `habitat_teste` ("tudo certo"). Build ESP-IDF `programacao` compilou (`bento_programacao.bin` = `0x1e62e0` B). Teste na placa (`COM7`): `NOT_RUN`.
- **CPH3:** fluxo completo com dados sintéticos e sem regressão na VibePulse.

## H4 — Saúde
- Ganchos instalados, ligação com o PC (MQTT/LAN), hora da última atualização por fonte. Dado antigo nunca aparece como atual.
- **CPH4:** desligar Lumen e ganchos um de cada vez e ver a tela certa.
> **Andamento H4 (02/12/2026):** `Configurações → Conexões` evoluiu para `Saúde` no alvo `programacao` (gancho `.saude` em `produto.h`/`produto_ganchos.c`, `settings_ui.c` e atalho tocando na barra de status da Casa Viva via `settings_conexoes_open()` e `!ui saude`). Mostra ligação com o PC, estado e hora da última leitura do Habitat (HTTP), saúde dos ganchos por agente (`Claude`, `Codex`, `AG`) somente quando o resumo é atual (dado antigo exibe "Desatualizado" e nunca aparece como atual) e Lumen/MQTT com hora da última atualização. Provado no simulador `-Produto programacao`: tudo OK, Lumen desligado (`tecla k`), ganchos desligados (`sem-ganchos`) e `cache-habitat` antigo no boot. Build ESP-IDF `programacao` compilou (`bento_programacao.bin` = `0x1e6fb0` B). Teste na placa (`COM7`): `NOT_RUN`.

## H5 — Aceite real
- Claude Code, Codex e Antigravity reais (junto com a P6 da VibePulse), incluindo um pedido de atenção respondido.
- **CPH5:** relatório da sessão neste arquivo.

## X1 — Depois do MVP
- Troca agendada Trabalho/Programação com adiar se houver atividade ou alarme; não trocar com relógio não confiável.
- Aprovar/negar ações pela placa (aprovação remota; exige decisão de segurança própria).
- Temas da Casa Viva no microSD.
