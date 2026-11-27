# Etapa: Assistente de voz

**Estado:** CP0, CP1 e CP2 aprovados; V3, V4, V5, V9.1–V9.2, V10 e V11.2/V11.4 implementadas e validadas pela USB aguardando testes presenciais e decisões (CP3, CP4, CP5, CP10). Atualizado em 26/11/2026.

**Objetivo:** a placa, na mesa, conversa em português do Brasil segurando para falar, anota tarefas, lembra das conversas e mostra o progresso com um personagem como rosto. Funciona sozinha e, com o Lumen por perto (mesma rede ou pelo relay), responde com voz pela placa; com o celular perto, troca tarefas e notificações com o Segunda Mente. Depois vira central da mesa: painel dos agentes, relógio com clima e agenda, lembretes.

**Decisões:** [questionário inicial](../questionario/2026-11-26-assistente-de-voz.md) (D1–D18) e [revisão pelos projetos de referência](../questionario/2026-11-26-revisao-referencias.md) (D19–D41). **Princípio:** assistente primeiro (D21); o token do ChatGPT fica na placa, porque o chatgpt.com bloqueia a Cloudflare (D41); o relay serve à ponte e à agenda.

Este arquivo é só um índice. Para trabalhar numa fase, leia apenas o documento dela.

| Fase | Resultado | Checkpoint | Estado | Documento |
|---|---|---|---|---|
| V0 | A placa transcreve e recebe resposta em texto pela assinatura | CP0 | Concluída 26/11 | [V0 — Conexão com a IA](assistente-de-voz/V0-CONEXAO.md) |
| V1 | Relay na Cloudflare testado; token do ChatGPT sai da placa se passar | CP1 | Concluída 26/11 (bloqueado: token fica na placa) | [V1 — Relay](assistente-de-voz/V1-RELAY.md) |
| V2 | Telas quadradas no design Segunda Mente, com o personagem como rosto | CP2 | Concluída 26/11 | [V2 — Telas e personagem](assistente-de-voz/V2-TELAS.md) |
| V3 | Conversa segurando para falar, com progresso na tela | CP3 | Em andamento (código pronto/validado USB; falta teste presencial 10 falas / CP3) | [V3 — Conversa](assistente-de-voz/V3-CONVERSA.md) |
| V4 | Anotar, listar e concluir tarefas por voz | CP4 | Em andamento (código pronto/validado USB+reboot; falta teste presencial / CP4) | [V4 — Tarefas](assistente-de-voz/V4-TAREFAS.md) |
| V5 | Persona e memória que sobrevive ao reinício | CP5 | Em andamento (código pronto/validado USB+reboot; falta aprovar nome e teste presencial / CP5) | [V5 — Persona e memória](assistente-de-voz/V5-PERSONA-MEMORIA.md) |
| V6 | Ponte com o Lumen: voz pela placa, tarefas no Lumen, local ou pelo relay | CP6 | Não iniciada | [V6 — Ponte com o Lumen](assistente-de-voz/V6-PONTE-LUMEN.md) |
| V7 | Ponte com o celular: tarefas com o Segunda Mente, notificações e configuração pelo app | CP7 | Não iniciada | [V7 — Ponte com o celular](assistente-de-voz/V7-PONTE-CELULAR.md) |
| V8 | Painel dos agentes: sua vez e aprovar ações (cota vem do Painel de uso) | CP8 | Não iniciada | [V8 — Painel dos agentes](assistente-de-voz/V8-PAINEL-AGENTES.md) |
| V9 | Relógio: clima, agenda do Google e configurar pelo celular | CP9 | Em andamento (V9.1 clima e V9.2 portal prontos/validados; falta confirmar Google Agenda V9.3–V9.5) | [V9 — Relógio](assistente-de-voz/V9-RELOGIO.md) |
| V10 | Lembretes e alarme com aviso na hora | CP10 | Em andamento (código pronto/validado USB+reboot 2 min; falta teste presencial de voz/som / CP10) | [V10 — Lembretes e alarme](assistente-de-voz/V10-LEMBRETES.md) |
| V11 | Cartão SD em uso pelo assistente | CP11 | Em andamento (V11.2 e V11.4 prontas; falta decidir uso/formatação FAT32 V11.1/V11.3) | [V11 — Cartão SD](assistente-de-voz/V11-CARTAO-SD.md) |
| V12 | Extras: casa, música, web, vários personagens | CP12 | Não iniciada | [V12 — Extras](assistente-de-voz/V12-EXTRAS.md) |

## Regras da etapa
- Os checkpoints são aprovados em ordem; o usuário testa na placa (COM7) antes de fechar cada um.
- Nenhum token, senha ou rede Wi-Fi entra no git: tudo fica em `firmware/sdkconfig` (menuconfig), na flash da placa ou nos segredos do Worker.
- Sem meta de tempo de resposta (D23): cada fase com voz mede o tempo no log e mostra o progresso na tela.
- Cada checkpoint fechado vira um commit no main, com a evidência no arquivo da fase.

## Testes presenciais pendentes (para quando o usuário estiver com a placa)
- **CP3 (V3 — Conversa):** fazer 10 conversas seguidas falando em português do Brasil (testando botão lateral GPIO18 e `Segure para falar` na tela, inclusive frase > 5 s), conferir `Ouvindo` -> `Pensando` -> texto chegando com boca animada, e depois ler `harness.py timings` para registrar os 10 tempos em [V3 — Conversa](assistente-de-voz/V3-CONVERSA.md).
- **CP4 (V4 — Tarefas):** dizer em voz alta `"anota comprar leite"` (e mais 2 pedidos seguidos), conferir a tela `Anotado` e a lista em `Tarefas`, concluir uma por voz e outra tocando na tela, e desligar/religar a placa confirmando que continuam salvas.
- **CP5 (V5 — Persona e memória):** aprovar o nome do personagem escolhido (cartões de `Mochi`, `Sprout`, `Peach` e `Nimbus` já ativos), contar algo em voz alta, reiniciar a placa, perguntar depois e conferir que lembrou sem piorar mais que 1 s o tempo medido na V3.
- **CP10 e V9.2 (V10 — Lembretes/Alarme e Portal):** testar um lembrete de 2 minutos falando em voz alta e ouvir os 3 toques no alto-falante (reiniciando antes da hora), testar o toque no relógio para abrir `Alarmes`, e conectar o celular na rede `SegundaMente-Placa` (`http://192.168.4.1`) para testar o formulário fora da rede local.
- **Decisões pendentes para destravar V9.3–V9.5, V11.1/V11.3 e V12:** confirmar se a agenda é mesmo o Google Agenda (e se autoriza o Worker da V1 para lê-la), decidir o que guardar no cartão SD (e se posso formatá-lo em FAT32 caso esteja em exFAT), e detalhar casa/música/pesquisa/personagens na V12; **V6–V8** dependem dos repositórios externos (`lumen`, `segundamente-app`) e de `PAINEL-DE-USO.md`.
