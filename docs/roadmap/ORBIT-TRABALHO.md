# Firmware Trabalho (Orbit)

**Faixa própria**, independente da [Programação/Habitat](HABITAT-PROGRAMACAO.md). Os dois andam em paralelo; o que é comum está no [núcleo e troca](DOIS-FIRMWARES.md). Origem: [Plano v0.1](dois-firmwares/PLANO-v0.1.md).

**Objetivo:** a placa como painel de trabalho do Orbit: retorno, mensagens, Meu Dia, agenda e alarmes. Desde a **D73 (02/12/2026)** a placa mostra tarefas e a última mensagem de clientes e pode pedir rascunho de resposta (envio só vira rascunho pendente, aprovado no notebook). Riscos aceitos: HTTP sem TLS na LAN com Bearer; placa vista ou perdida. Bipe curto (D12).

**Alvo de build:** `-DPRODUTO=trabalho` (`firmware/sdkconfig.trabalho`). Simulador: `tools/simulador/compilar.ps1 -Produto trabalho`. Serviço do lado do Orbit: `orbit-pj/src/device.ts`.

| Fase | Resultado | Checkpoint | Estado | Documento |
|---|---|---|---|---|
| O1 | Contrato do resumo do Orbit para a placa (só contagens), com fixture | CPO1 | Concluída (contrato aprovado) | [Trabalho / Orbit](dois-firmwares/O-ORBIT.md) |
| O2 | Rota e credencial de leitura no Orbit (decisão registrada no Orbit) | CPO2 | Em andamento (código pronto no Orbit, sem commit; falta D69) | [Trabalho / Orbit](dois-firmwares/O-ORBIT.md) |
| O3 | Caminho do dado até a placa, com cache e "Desatualizado" | CPO3 | Em andamento (testado no simulador com o Orbit real) | [Trabalho / Orbit](dois-firmwares/O-ORBIT.md) |
| O4 | Telas do firmware Trabalho com fixture e depois com dado real | CPO4 | Em andamento (telas, bipe D12 e alarme prontos; falta F0) | [Trabalho / Orbit](dois-firmwares/O-ORBIT.md) |
| O5 | Tarefas do Trabalho vêm do Meu Dia do Orbit (D4; depende da C2 do Orbit) | CPO5 | Em andamento (concluir e adiar funcionam; falta teste na placa) | [Trabalho / Orbit](dois-firmwares/O-ORBIT.md) |
| O6 | Aceite real: um dia de trabalho usando só o firmware Trabalho | CPO6 | Não iniciada | [Trabalho / Orbit](dois-firmwares/O-ORBIT.md) |

## Ordem
O1 → O2 → O3 → O4 → O5 → (F2–F4 no núcleo comum, só para a troca) → O6.

## Regras da etapa
- Herdadas do [Firmware enxuto](FIRMWARE.md): o harness USB continua no build de teste; nenhuma fase aumenta a RAM interna estática acima de 117.874 B sem justificar; dados do usuário nunca são apagados, mudanças de formato migram.
- Não apagar a flash, nem alterar bootloader ou partições na placa em uso sem autorização específica. Não mexer em eFuses.
- D73 revoga "sem dado de cliente" só para Trabalho: nome e trecho de mensagem podem aparecer na tela, sanitizados e truncados. Continua proibido telefone, JID, valor e `client_id` no payload, e qualquer nome/texto em logs (serviço ou serial). Mensagem só em RAM. Usar fixtures nos testes.
- Mudança no Orbit segue o `AGENTS.md` do Orbit (decisão registrada, spec em `docs/features/`, testes no próprio Orbit) e não entra nos commits do Bento.
- Sem voz. Concluir/adiar tarefa e pedir rascunho de resposta valem pela placa (D73); aprovar e enviar o rascunho que a placa gerou vale pela placa (D74, 02/12/2026; revoga a D7 só nesse ponto); no Trabalho, só um bipe curto de aviso (D12).
- Artes atuais dos moradores (D6), só para uso pessoal; rever o `NOTICE.md` do Habitat antes de publicar ou distribuir.
- Teste não executado é `NOT_RUN`. Cada checkpoint fechado vira commit no main com a evidência no documento do bloco.

**Andamento D73 (02/12/2026):** Meu Dia com todas as tarefas e clientes (lista rolável, `orbit.tasks` v2), Mensagens com a última sem resposta e fluxo gerar → confirmar → enviar (D74: Enviando…, Enviado, Não enviado, Envio incerto; `orbit.message` v1). Contratos em `dois-firmwares/contratos/`. Provado no simulador e nos testes deno do Orbit; falta gravar e testar na placa com o Orbit real.
