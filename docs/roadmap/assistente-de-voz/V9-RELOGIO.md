# V9 — Relógio

**Estado:** Não iniciada. **Checkpoint:** CP9. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** a tela de descanso mostra o clima de agora e de amanhã e a agenda do dia do Google Agenda, e o usuário configura Wi-Fi, cidade e o resto por uma página no celular (D31, D32).

**Pré-requisito:** CP8 aprovado.

## Subfases
- [ ] **V9.1** Clima pelo open-meteo (sem chave): temperatura de agora, ícone, máxima e ícone de amanhã, atualizados de hora em hora.
- [ ] **V9.2** Configurar pelo celular: a placa cria uma rede própria e serve uma página para Wi-Fi, cidade e outras opções, como no ESP32-S3-LVGL-Clock; a tela de Wi-Fi da D18 continua.
- [ ] **V9.3** Confirmar com o usuário que o calendário é o Google Agenda (Suposição da revisão).
- [ ] **V9.4** Acesso ao Google Agenda guardado no relay da V1; a placa lê os compromissos do dia de qualquer rede (D32). Se o relay não existir, voltar à decisão.
- [ ] **V9.5** Agenda do dia na tela de descanso, ao lado do clima e do personagem.

## Aceite (CP9)
- O clima na placa bate com o open-meteo da cidade configurada.
- Um compromisso criado no Google Agenda aparece na placa em até 15 minutos, sem o PC ligado.
- A configuração pelo celular troca a rede Wi-Fi e a cidade sem recompilar.
