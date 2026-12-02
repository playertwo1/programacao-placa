# Etapa: Dois firmwares na mesma placa (Trabalho/Orbit e Programação/Agent Habitat)

**Estado:** definição. Nenhuma fase iniciada; questionário concluído (D1–D12) em [2026-12-01-dois-firmwares](../questionario/2026-12-01-dois-firmwares.md). Atualizado em 01/12/2026.

**Objetivo:** a placa carrega dois firmwares, Trabalho (Orbit) e Programação (Agent Habitat), e troca entre eles por Configurações, com reinício, sem cabo, sem regravar a flash e sem perder tarefas ou alarmes.

**Origem:** [Plano v0.1](dois-firmwares/PLANO-v0.1.md), de 01/12/2026. **Ordem decidida por Rafael:** primeiro o Orbit, depois o Habitat. **Princípio:** um repositório, um núcleo comum e dois alvos; nenhum dado de cliente na placa; dado ausente aparece como "Indisponível", nunca como zero.

Este arquivo é só um índice. Para trabalhar numa fase, leia apenas o documento do bloco.

| Fase | Resultado | Checkpoint | Estado | Documento |
|---|---|---|---|---|
| F0 | Núcleo comum e dois alvos de build, sem mudar o que a placa faz hoje | CPF0 | Em andamento (F0.1, F0.2 e F0.3 feitos: `bento_core` separado e os dois alvos compilam; falta só a prova na `COM7`) | [Fundação](dois-firmwares/F-FUNDACAO.md) |
| F1 | Formato único de tarefas, alarmes e configurações, com versão; caches separados por firmware | CPF1 | Em andamento (F1.1 feito e provado no simulador; falta teste de troca na placa) | [Fundação](dois-firmwares/F-FUNDACAO.md) |
| F2 | Novo mapa de partições validado e tamanhos medidos, sem gravar a placa em uso | CPF2 | Em andamento (mapa gerado e medido; falta só a revisão do Rafael antes do F3) | [Fundação](dois-firmwares/F-FUNDACAO.md) |
| F3 | Backup completo, restauração provada e autorização para mexer na placa | CPF3 | Não iniciada | [Fundação](dois-firmwares/F-FUNDACAO.md) |
| F4 | Troca por Configurações, autoteste e retorno automático; 5 ciclos A → B → A com e sem rede | CPF4 | Não iniciada | [Fundação](dois-firmwares/F-FUNDACAO.md) |
| O1 | Contrato do resumo do Orbit para a placa (só contagens), com fixture | CPO1 | Concluída (contrato aprovado) | [Trabalho / Orbit](dois-firmwares/O-ORBIT.md) |
| O2 | Rota e credencial de leitura no Orbit (decisão registrada no Orbit) | CPO2 | Em andamento (código pronto no Orbit, sem commit; falta D69) | [Trabalho / Orbit](dois-firmwares/O-ORBIT.md) |
| O3 | Caminho do dado até a placa, com cache e "Desatualizado" | CPO3 | Em andamento (testado no simulador com o Orbit real) | [Trabalho / Orbit](dois-firmwares/O-ORBIT.md) |
| O4 | Telas do firmware Trabalho com fixture e depois com dado real | CPO4 | Em andamento (telas, bipe D12 e alarme prontos; falta F0) | [Trabalho / Orbit](dois-firmwares/O-ORBIT.md) |
| O5 | Tarefas do Trabalho vêm do Meu Dia do Orbit (D4; depende da C2 do Orbit) | CPO5 | Em andamento (concluir e adiar funcionam; falta teste na placa) | [Trabalho / Orbit](dois-firmwares/O-ORBIT.md) |
| O6 | Aceite real: um dia de trabalho usando só o firmware Trabalho | CPO6 | Não iniciada | [Trabalho / Orbit](dois-firmwares/O-ORBIT.md) |
| H1 | Placa lê o Habitat direto por um acesso só leitura novo no Habitat (D5) | CPH1 | Em andamento (contrato `habitat.summary` v1, leitor e cache na placa prontos; falta o acesso no repositório do Habitat) | [Programação / Habitat](dois-firmwares/H-HABITAT.md) |
| H2 | Casa Viva: 8 cenas, artes atuais dos moradores, entrar, trabalhar, comemorar e voltar | CPH2 | Em andamento (máquina de estados e cenas 000–111 com formas simples, provadas no simulador; faltam as artes convertidas, H2.1, e a medição de FPS na placa) | [Programação / Habitat](dois-firmwares/H-HABITAT.md) |
| H3 | Telas existentes ligadas à Casa Viva: Agentes, NEEDS YOU, Uso, histórico e avisos de conclusão | CPH3 | Não iniciada | [Programação / Habitat](dois-firmwares/H-HABITAT.md) |
| H4 | Tela Saúde: ganchos, ligação com o PC e hora da última atualização | CPH4 | Não iniciada | [Programação / Habitat](dois-firmwares/H-HABITAT.md) |
| H5 | Aceite real com Claude Code, Codex e Antigravity de verdade | CPH5 | Não iniciada | [Programação / Habitat](dois-firmwares/H-HABITAT.md) |
| X1 | Depois do MVP: troca agendada, aprovar/negar pela placa, temas no microSD | — | Fora do MVP | [Programação / Habitat](dois-firmwares/H-HABITAT.md) |

## Ordem
F0 → F1 → O1 → O2 → O3 → O4 (build único Trabalho gravado pela USB, D3) → F2 → F3 → F4 → O5/O6 → H1 → H2 → H3 → H4 → H5. A fundação de partições (F2–F4) só grava a placa depois de F3 fechado.

## Regras da etapa
- Herdadas do [Firmware enxuto](FIRMWARE.md): o harness USB continua no build de teste; nenhuma fase aumenta a RAM interna estática acima de 117.874 B sem justificar; dados do usuário nunca são apagados, mudanças de formato migram.
- Não apagar a flash, nem alterar bootloader ou partições na placa em uso sem autorização específica. Não mexer em eFuses.
- Nada de nome, telefone, texto de mensagem, valor ou `client_id` de cliente na placa, no payload ou nos logs. Usar fixtures nos testes.
- Mudança no Orbit segue o `AGENTS.md` do Orbit (decisão registrada, spec em `docs/features/`, testes no próprio Orbit) e não entra nos commits do Bento.
- Os dois firmwares só mostram e acompanham; sem voz e sem aprovar ações pela placa (D7); no Trabalho, só um bipe curto de aviso (D12).
- Artes atuais dos moradores (D6), só para uso pessoal; rever o `NOTICE.md` do Habitat antes de publicar ou distribuir.
- Teste não executado é `NOT_RUN`. Cada checkpoint fechado vira commit no main com a evidência no documento do bloco.
