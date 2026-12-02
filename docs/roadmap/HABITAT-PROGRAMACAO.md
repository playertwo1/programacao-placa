# Firmware Programação (Agent Habitat)

**Faixa própria**, independente do [Trabalho/Orbit](ORBIT-TRABALHO.md). Os dois andam em paralelo; o que é comum está no [núcleo e troca](DOIS-FIRMWARES.md). Origem: [Plano v0.1](dois-firmwares/PLANO-v0.1.md).

**Objetivo:** a placa como painel de programação: Casa Viva (3 moradores, 8 cenas), agentes, NEEDS YOU, Uso, histórico e Saúde. Só mostra e acompanha (D7).

**Alvo de build:** `-DPRODUTO=programacao` (`firmware/sdkconfig.programacao`). Simulador: `tools/simulador/compilar.ps1`. Fonte do dado: Habitat direto pela rede local (D5) e Lumen/MQTT para Uso.

| Fase | Resultado | Checkpoint | Estado | Documento |
|---|---|---|---|---|
| H1 | Placa lê o Habitat direto por um acesso só leitura novo no Habitat (D5) | CPH1 | Em andamento (H1.2 no `agent-habitat` e H1.3 na placa/simulador prontos; falta CPH1 real na `COM7`) | [Programação / Habitat](dois-firmwares/H-HABITAT.md) |
| H2 | Casa Viva: 8 cenas, artes atuais dos moradores, entrar, trabalhar, comemorar e voltar | CPH2 | Concluída no simulador e build ESP-IDF (4 temas e 221 sprites embutidos; `bento_programacao.bin` = `2.307.168` B / `26,66%` livre em `3 MiB`; suíte `testar_programacao.py`; medição FPS na `COM7` `NOT_RUN`) | [Programação / Habitat](dois-firmwares/H-HABITAT.md) |
| H3 | Telas existentes ligadas à Casa Viva: Agentes, NEEDS YOU, Uso, histórico e avisos de conclusão | CPH3 | Concluída no simulador e build ESP-IDF (COM7 `NOT_RUN`) | [Programação / Habitat](dois-firmwares/H-HABITAT.md) |
| H4 | Tela Saúde: ganchos, ligação com o PC e hora da última atualização | CPH4 | Concluída no simulador e build ESP-IDF (COM7 `NOT_RUN`) | [Programação / Habitat](dois-firmwares/H-HABITAT.md) |
| H5 | Aceite real com Claude Code, Codex e Antigravity de verdade | CPH5 | Não iniciada | [Programação / Habitat](dois-firmwares/H-HABITAT.md) |
| X1 | Depois do MVP: troca agendada, aprovar/negar pela placa, temas no microSD | — | Fora do MVP | [Programação / Habitat](dois-firmwares/H-HABITAT.md) |

## Ordem
H1 → H2 → H3 → H4 → H5. X1 só depois do MVP.

## Regras da etapa
- Herdadas do [Firmware enxuto](FIRMWARE.md): o harness USB continua no build de teste; nenhuma fase aumenta a RAM interna estática acima de 117.874 B sem justificar; dados do usuário nunca são apagados, mudanças de formato migram.
- Não apagar a flash, nem alterar bootloader ou partições na placa em uso sem autorização específica. Não mexer em eFuses.
- Nada de nome, telefone, texto de mensagem, valor ou `client_id` de cliente na placa, no payload ou nos logs. Usar fixtures nos testes.
- Mudança no Orbit segue o `AGENTS.md` do Orbit (decisão registrada, spec em `docs/features/`, testes no próprio Orbit) e não entra nos commits do Bento.
- Os dois firmwares só mostram e acompanham; sem voz e sem aprovar ações pela placa (D7); no Trabalho, só um bipe curto de aviso (D12).
- Artes atuais dos moradores (D6), só para uso pessoal; rever o `NOTICE.md` do Habitat antes de publicar ou distribuir.
- Teste não executado é `NOT_RUN`. Cada checkpoint fechado vira commit no main com a evidência no documento do bloco.
