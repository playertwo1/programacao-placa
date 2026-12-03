# Dois firmwares na mesma placa: núcleo comum e troca

**Dividido em 02/12/2026:** cada firmware tem seu próprio roadmap, e eles andam em paralelo.
- [Firmware Trabalho (Orbit)](ORBIT-TRABALHO.md) — fases O1–O6
- [Firmware Programação (Agent Habitat)](HABITAT-PROGRAMACAO.md) — fases H1–H5 e X1
- Este arquivo guarda só o que é comum: fases F0–F4 (núcleo, dados, partições, backup, troca).

**Estado em 02/12/2026 (noite):** núcleo separado (`bento_core`), **triplo boot (`Trabalho` `ota_0` ↔ `Programação` `ota_1` ↔ `Pokémon/TamaPoke` `ota_2`)** compilado, gravado e validado na `COM7` preservando `24` tarefas e `12` memórias nos 3 modos. O questionário inicial (D1–D12) está em [2026-12-01-dois-firmwares](../questionario/2026-12-01-dois-firmwares.md).

**Objetivo:** a placa carrega os sistemas (`Trabalho`/Orbit, `Programação`/Agent Habitat e `Pokémon`/TamaPoke) e troca entre eles por Configurações, com reinício, sem cabo, sem regravar a flash e sem perder tarefas ou alarmes.

**Origem:** [Plano v0.1](dois-firmwares/PLANO-v0.1.md), de 01/12/2026. **Ordem (revista em 02/12/2026):** Orbit e Habitat andam em paralelo, cada um no seu roadmap. **Princípio:** um repositório, um núcleo comum e dois alvos; nenhum dado de cliente na placa; dado ausente aparece como "Indisponível", nunca como zero.

Este arquivo é só um índice. Para trabalhar numa fase, leia apenas o documento do bloco.

| Fase | Resultado | Checkpoint | Estado | Documento |
|---|---|---|---|---|
| F0 | Núcleo comum e dois alvos de build, sem mudar o que a placa faz hoje | CPF0 | Concluída (`bento_core` separado, os dois alvos compilam e `programacao` validado na `COM7` com `!ping`, `!casa bench` e telas principais) | [Fundação](dois-firmwares/F-FUNDACAO.md) |
| F1 | Formato único de tarefas, alarmes e configurações, com versão; caches separados por firmware | CPF1 | Em andamento (F1.1 completo com tarefas, alarmes e NVS `"ui"/"cfg_v"`, e F1.3 preparados e provados no simulador; falta teste de troca na placa) | [Fundação](dois-firmwares/F-FUNDACAO.md) |
| F2 | Tamanhos medidos contra a tabela real da placa (decidido manter: app0/app1 de 3 MiB), sem gravar partições | CPF2 | Concluída no repositório (Trabalho `27,01%` e Programação `26,28%` de folga; `ffat` montada em `COM7`; F2.4 respeitado em `troca.c`) | [Fundação](dois-firmwares/F-FUNDACAO.md) |
| F3 | Backup completo, restauração provada e autorização para mexer na placa | CPF3 | Em andamento. Backup completo conferido por hash. Prova de restauração pendente | [Fundação](dois-firmwares/F-FUNDACAO.md) |
| F4 | Troca por Configurações, autoteste e retorno automático; 5 ciclos A → B → A com e sem rede | CPF4 | Em andamento (triplo boot `Trabalho` `ota_0` ↔ `Programação` `ota_1` ↔ `TamaPoke` `ota_2` validado nos 3 alvos na `COM7` e no simulador `f1_f4_teste`; faltam os 5 ciclos formais offline/queda de energia para fechar `CPF4`) | [Fundação](dois-firmwares/F-FUNDACAO.md) |

## Ordem
F0 → F1 (feitos no simulador); F2 → F3 → F4 só depois que os dois firmwares estiverem utilizáveis. As faixas O e H seguem em paralelo, cada uma no seu roadmap.

## Regras da etapa
- Herdadas do [Firmware enxuto](FIRMWARE.md): o harness USB continua no build de teste; nenhuma fase aumenta a RAM interna estática acima de 117.874 B sem justificar; dados do usuário nunca são apagados, mudanças de formato migram.
- Não apagar a flash, nem alterar bootloader ou partições na placa em uso sem autorização específica. Não mexer em eFuses.
- Nada de nome, telefone, texto de mensagem, valor ou `client_id` de cliente na placa, no payload ou nos logs. Usar fixtures nos testes.
- Mudança no Orbit segue o `AGENTS.md` do Orbit (decisão registrada, spec em `docs/features/`, testes no próprio Orbit) e não entra nos commits do Bento.
- Os dois firmwares só mostram e acompanham; sem voz e sem aprovar ações pela placa (D7); no Trabalho, só um bipe curto de aviso (D12).
- Artes atuais dos moradores (D6), só para uso pessoal; rever o `NOTICE.md` do Habitat antes de publicar ou distribuir.
- Teste não executado é `NOT_RUN`. Cada checkpoint fechado vira commit no main com a evidência no documento do bloco.
