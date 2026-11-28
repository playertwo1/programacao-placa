# Etapa: Assistente de voz

**Estado:** CP0, CP1 e CP2 concluídos; código de todas as fases restantes (`V3` a `V12`) implementado neste repositório e validado pela USB na `COM7` e por autotestes locais em 27/11/2026, aguardando apenas testes presenciais, decisões de produto do usuário e integrações em repositórios externos.

**Objetivo:** a placa, na mesa, conversa em português do Brasil segurando para falar, anota tarefas, lembra das conversas e mostra o progresso com um personagem como rosto. Funciona sozinha e, com o Lumen por perto (mesma rede ou pelo relay), responde com voz pela placa; com o celular perto, troca tarefas e notificações com o Segunda Mente. Depois vira central da mesa: painel dos agentes, relógio com clima e agenda, lembretes e extras.

**Decisões:** [questionário inicial](../questionario/2026-11-26-assistente-de-voz.md) (D1–D18) e [revisão pelos projetos de referência](../questionario/2026-11-26-revisao-referencias.md) (D19–D41). **Princípio:** assistente primeiro (D21); o token do ChatGPT fica na placa, porque o chatgpt.com bloqueia a Cloudflare (D41); o relay serve ao painel de uso, à ponte criptografada e à agenda.

Este arquivo é só um índice. Para trabalhar numa fase, leia apenas o documento dela.

| Fase | Resultado | Checkpoint | Estado | Documento |
|---|---|---|---|---|
| V0 | A placa transcreve e recebe resposta em texto pela assinatura | CP0 | Concluída 26/11 | [V0 — Conexão com a IA](assistente-de-voz/V0-CONEXAO.md) |
| V1 | Relay na Cloudflare testado; token do ChatGPT sai da placa se passar | CP1 | Concluída 26/11 (ChatGPT bloqueia CF; relay expandido para uso/ponte/agenda em 27/11) | [V1 — Relay](assistente-de-voz/V1-RELAY.md) |
| V2 | Telas quadradas no design Segunda Mente, com o personagem como rosto | CP2 | Concluída 26/11 | [V2 — Telas e personagem](assistente-de-voz/V2-TELAS.md) |
| V3 | Conversa segurando para falar, com progresso na tela | CP3 | Código pronto/validado USB; falta teste presencial de 10 falas no mic (CP3) | [V3 — Conversa](assistente-de-voz/V3-CONVERSA.md) |
| V4 | Anotar, listar e concluir tarefas por voz | CP4 | Código pronto/validado USB+reboot; falta teste presencial por voz (CP4) | [V4 — Tarefas](assistente-de-voz/V4-TAREFAS.md) |
| V5 | Persona e memória que sobrevive ao reinício | CP5 | Código pronto/validado USB+reboot; falta aprovar nome e teste presencial (CP5) | [V5 — Persona e memória](assistente-de-voz/V5-PERSONA-MEMORIA.md) |
| V6 | Ponte com o Lumen: voz pela placa, tarefas no Lumen, local ou pelo relay | CP6 | Tarefas e pareamento passaram ao MQTT (27/11); voz e painel seguem. Código pronto (`hub.c`, `audio.c`, `bridge.py`, `/v1/bridge`) e validado (`!hub test` + `--self-test`); falta teste acústico presencial | [V6 — Ponte com o Lumen](assistente-de-voz/V6-PONTE-LUMEN.md) |
| V7 | Ponte com o celular: tarefas com o Segunda Mente, notificações e configuração pelo app | CP7 | Substituída pelo MQTT em 27/11 (BLE removido). Antes: Firmware NimBLE pronto e validado com Wi-Fi+TLS (`!ble test`, `min_int=15076`); falta cliente no app Android externo e teste presencial | [V7 — Ponte com o celular](assistente-de-voz/V7-PONTE-CELULAR.md) |
| V8 | Painel dos agentes: sua vez e aprovar ações (cota vem do Painel de uso) | CP8 | Código pronto (`hub.c`, `tokenserver.py`, `hook.py`, trava 2 s) e validado (`!hub test`); falta ativar hook no PC e testar ao vivo | [V8 — Painel dos agentes](assistente-de-voz/V8-PAINEL-AGENTES.md) |
| V9 | Relógio: clima, agenda do Google e configurar pelo celular | CP9 | Código pronto (clima, portal expandido, `/v1/agenda` ICS e descanso) e validado; falta confirmar Google Agenda, `wrangler deploy` e celular real | [V9 — Relógio](assistente-de-voz/V9-RELOGIO.md) |
| V10 | Lembretes e alarme com aviso na hora | CP10 | Código pronto/validado USB+reboot 2 min; falta teste presencial de voz/alto-falante (CP10) | [V10 — Lembretes e alarme](assistente-de-voz/V10-LEMBRETES.md) |
| V11 | Cartão SD em uso pelo assistente | CP11 | Concluída 27/11 (`EZSD1` 57.6 GB backupeado, formatado FAT32, `mounted=1 rw=1` pós-reboot) | [V11 — Cartão SD](assistente-de-voz/V11-CARTAO-SD.md) |
| V12 | Extras: casa, música, web, vários personagens | CP12 | Código pronto (`extras.c`, 4 tools; a música foi removida em 28/11 e Casa/Pesquisa ficam só como tools de voz, sem telas) e validado (`!extras test`); falta fechar preferências V12.1–V12.4 e testar por voz | [V12 — Extras](assistente-de-voz/V12-EXTRAS.md) |

## Regras da etapa
- Os checkpoints são aprovados em ordem; o usuário testa na placa (`COM7`) antes de fechar cada um.
- Nenhum token, senha ou rede Wi-Fi entra no git: tudo fica em `firmware/sdkconfig` (menuconfig), na flash da placa ou nos segredos do Worker.
- Sem meta de tempo de resposta (D23): cada fase com voz mede o tempo no log e mostra o progresso na tela.
- Cada checkpoint fechado vira um commit no main, com a evidência no arquivo da fase.

## Resumo consolidado de testes presenciais pendentes
Veja o checklist unificado em [ROADMAP.md](../../ROADMAP.md#pendencias-presenciais-para-quando-voce-voltar).
