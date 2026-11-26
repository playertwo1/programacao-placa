# V3 — Conversa

**Estado:** Não iniciada. **Checkpoint:** CP3. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** segurando o botão lateral ou o dedo na tela, o usuário fala em português do Brasil; ao soltar, a placa responde mostrando o progresso com o personagem e o texto aparecendo aos poucos.

**Pré-requisito:** CP2 aprovado.

## Subfases
- [ ] **V3.1** Segurar para falar: botão lateral (verificar o pino no esquema da Waveshare; o esp32-pager usa GPIO18, ativo em nível baixo) ou dedo na tela; soltar encerra a gravação (D24).
- [ ] **V3.2** Gravar enquanto segura, sem limite fixo de 4 s, com um teto de segurança.
- [ ] **V3.3** Mostrar o texto da resposta enquanto chega, com o personagem falando (D23, D30).
- [ ] **V3.4** Instrução de idioma e tom: português do Brasil, 1 a 3 frases (D8, D9).
- [ ] **V3.5** Medir no log o tempo do fim da fala até o primeiro texto, em 10 tentativas, só para referência (D23).

## Aceite (CP3)
- 10 conversas seguidas segurando para falar, sem frase cortada e sem travar.
- A tela mostra ouvindo, pensando e o texto chegando em todas.
- Tempos das 10 tentativas registrados neste arquivo (sem meta, D23).
