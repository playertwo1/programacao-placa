# U1 — Tela de uso (rede de casa)

**Estado:** Não iniciada. **Checkpoint:** CPU1. **Índice:** [PAINEL-DE-USO](../PAINEL-DE-USO.md).

**Resultado:** com o PC ligado na mesma rede, a placa mostra as barras de 5 h e da semana do Claude e do Codex, com o tempo até zerar, atualizadas a cada 30 s.

**Pré-requisito:** V0 do assistente de voz commitada.

## Subfases
- [ ] **U1.1** Rodar o tokenserver do VibePulse no PC (Windows) e conferir `curl http://localhost:8737/api/tokens`. Verificar onde está o login do Claude neste PC (o tokenserver procura `%USERPROFILE%\.claude\.credentials.json`; não verificado aqui) e se o Codex responde.
- [ ] **U1.2** Decidir com o usuário se o tokenserver roda sozinho (Agendador de Tarefas) ou dentro do Lumen.
- [ ] **U1.3** Endereço do PC na placa: menuconfig ou descoberta na rede (o VibePulse tem `service_discovery.c`); decidir o mais simples.
- [ ] **U1.4** Firmware: buscar `/api/tokens` a cada 30 s, ler só os campos de 5 h e semana com cJSON, tratar `null` e dado velho (`...Stale`).
- [ ] **U1.5** Tela nova (deslizar a partir da tela de descanso): Claude e Codex, barra de 5 h e da semana, "zera em Xh Ymin"; traços quando não houver dado.
- [ ] **U1.6** PC desligado ou tokenserver parado: a tela mostra "sem dados do PC" e o resto da placa continua funcionando.

## Aceite (CPU1)
- Os números na placa batem com os do tokenserver (`/api/tokens`) e com o que o Claude/Codex mostram.
- Desligando o tokenserver, a tela avisa em até 1 minuto, sem travar a placa.
- Nenhum token aparece no log da placa nem no git.
