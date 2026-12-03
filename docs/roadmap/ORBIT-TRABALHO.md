# Firmware Trabalho (Orbit)

**Faixa própria**, independente da [Programação/Habitat](HABITAT-PROGRAMACAO.md). Os dois andam em paralelo; o que é comum está no [núcleo e troca](DOIS-FIRMWARES.md). Origem: [Plano v0.1](dois-firmwares/PLANO-v0.1.md).

**Objetivo:** a placa como painel de trabalho do Orbit: retorno, mensagens, Meu Dia, agenda e alarmes. Desde a **D73 (02/12/2026)** a placa mostra tarefas e a última mensagem de clientes e pode pedir rascunho de resposta (envio só vira rascunho pendente, aprovado no notebook). Riscos aceitos: HTTP sem TLS na LAN com Bearer; placa vista ou perdida. Bipe curto (D12).

**Alvo de build:** `-DPRODUTO=trabalho` (`firmware/sdkconfig.trabalho`). Simulador: `tools/simulador/compilar.ps1 -Produto trabalho`. Serviço do lado do Orbit: `orbit-pj/src/device.ts`.

| Fase | Resultado | Checkpoint | Estado | Documento |
|---|---|---|---|---|
| O1 | Contrato do resumo do Orbit para a placa (contagens, tarefas v2, agenda v1, mensagem v1), com fixtures | CPO1 | Concluída (`ORBIT-SUMMARY-v1`, `ORBIT-TASKS-v1`, `ORBIT-AGENDA-v1`, `ORBIT-MESSAGE-v1` + `validar_orbit_summary.py`) | [Trabalho / Orbit](dois-firmwares/O-ORBIT.md) |
| O2 | Rota e credencial do Orbit para a placa + canal D74 | CPO2 | Implementada e testada (`device_test`/`agenda`/`d73`/`d74`: `28 passed | 0 failed`; porta `8090` e ponte `/device/drafts` `8081` autenticados ao vivo); falta envio real D74 na prática | [Trabalho / Orbit](dois-firmwares/O-ORBIT.md) |
| O3 | Caminho do dado até a placa, com cache e "Desatualizado" | CPO3 | Validado ao vivo em `Rafael 2` (`192.168.18.212` → `192.168.18.165:8090`, backoff ≤ 60s); pendentes aceite em `Tenda_2.4G` e suspensão real do notebook | [Trabalho / Orbit](dois-firmwares/O-ORBIT.md) |
| O4 | Telas do firmware Trabalho (Hoje interativa, Mensagens 3 opções, Meu Dia, Agenda com ações, Alarmes, Mais, Configurações enxutas e volta por gesto) | CPO4 | Implementadas, validadas no simulador (`orbit_teste` / `f1_f4_teste`) e gravadas na `COM7` (`2.363.536` B, zero stack overflow); falta aceite tátil completo na placa | [Trabalho / Orbit](dois-firmwares/O-ORBIT.md) |
| O5 | Tarefas do Trabalho vêm do Meu Dia do Orbit + criar/editar/alarme/adiar/concluir sem duplicar (D4, D73) | CPO5 | Implementado nos dois lados (`POST/edit/done/snooze` no Orbit + `+ Nova`/editar/alarme/adiar/concluir em `Meu Dia` e `Agenda` na placa); falta aceite ponta a ponta com uso real | [Trabalho / Orbit](dois-firmwares/O-ORBIT.md) |
| O6 | Aceite real: um dia de trabalho usando só o firmware Trabalho | CPO6 | Não iniciada | [Trabalho / Orbit](dois-firmwares/O-ORBIT.md) |

## Ordem
O1 → O2 → O3 → O4 → O5 → (F2–F4 no núcleo comum, só para a troca) → O6.

## Regras da etapa
- Herdadas do [Firmware enxuto](FIRMWARE.md): o harness USB continua no build de teste; nenhuma fase aumenta a RAM interna estática acima de 117.874 B sem justificar; dados do usuário nunca são apagados, mudanças de formato migram.
- Não apagar a flash, nem alterar bootloader ou partições na placa em uso sem autorização específica. Não mexer em eFuses.
- D73 revoga "sem dado de cliente" só para Trabalho: nome e trecho de mensagem podem aparecer na tela, sanitizados e truncados. Continua proibido telefone, JID, valor e `client_id` no payload, e qualquer nome/texto em logs (serviço ou serial). Mensagem só em RAM. Usar fixtures nos testes.
- Mudança no Orbit segue o `AGENTS.md` do Orbit (decisão registrada, spec em `docs/features/`, testes no próprio Orbit) e não entra nos commits do Bento.
- Sem voz. Concluir/adiar/editar/criar tarefa, editar/concluir evento de Agenda, e pedir rascunho (3 opções) valem pela placa (D73); aprovar e enviar a opção escolhida pela placa vale pela placa (D74, 02/12/2026); no Trabalho, só um bipe curto de aviso (D12).
- Artes atuais dos moradores (D6), só para uso pessoal; rever o `NOTICE.md` do Habitat antes de publicar ou distribuir.
- Teste não executado é `NOT_RUN`. Cada checkpoint fechado vira commit no main com a evidência no documento do bloco.

**Andamento O2–O5 (02/12/2026, noite):** `bento_trabalho.bin` (`2.363.536` B em `0x10000`, `ota_0` do triplo boot com `Programação` em `0x310000` e `TamaPoke` em `0x610000`) validado na `COM7` com `28` testes Deno no Orbit, simulador `orbit_teste`/`f1_f4_teste` OK e ponte `127.0.0.1:8081/device/drafts` autenticando `device.secret` (`401` sem segredo, `400` com `{}`). Contratos em `dois-firmwares/contratos/`. Envio real de mensagem para cliente na ponte permanece `NOT_RUN` aguardando disparo intencional do usuário.
