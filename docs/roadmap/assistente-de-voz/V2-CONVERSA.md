# V2 — Conversa

**Estado:** Não iniciada. **Checkpoint:** CP2. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** um toque na tela inicia uma conversa por voz em português do Brasil, com as telas de estado de V1 e o tempo de resposta medido.

**Pré-requisito:** CP1 aprovado.

## Subfases
- [ ] **V2.1** Toque na tela abre a escuta; novo toque (ou silêncio) encerra a fala (D7).
- [ ] **V2.2** Enviar o áudio em fluxo contínuo enquanto o usuário fala, em vez de gravar tudo antes.
- [ ] **V2.3** Tocar a resposta assim que o primeiro áudio chega e mostrar o texto na tela (D11).
- [ ] **V2.4** Instrução de idioma e tom: português do Brasil, 1 a 3 frases (D8, D9).
- [ ] **V2.5** Medir no log o tempo do fim da fala até o começo da resposta, em 10 tentativas.

## Aceite (CP2)
- Mediana de 10 tentativas de no máximo 3 segundos do fim da fala ao começo da resposta (D13).
- Se passar de 3 s, parar e reabrir o questionário antes de V3.
