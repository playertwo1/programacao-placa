# V1 — Telas

**Estado:** Não iniciada. **Checkpoint:** CP1. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** todas as telas do assistente existem na placa no estilo Segunda Mente (fundo preto puro, texto marfim, âmbar só no que importa), com acentos em português.

**Pré-requisito:** CP0 aprovado; imagens de referência geradas pelo Codex a partir de [docs/design/pedido-codex-telas.md](../../design/pedido-codex-telas.md) e aprovadas pelo usuário.

## Subfases
- [x] **V1.1** Gerar as imagens de referência com o Codex e salvar em `docs/design/referencias/`; o usuário aprova ou pede ajustes. Evidência: 18 telas 480×480 + prancha no commit d7eb30e, aprovadas pelo usuário em 26/11/2026. Pendências para a implementação: navegação entre telas (voltar ao descanso), lista com mais de 3 tarefas, e o que fazer em "Limite atingido".
- [ ] **V1.2** Trocar a fonte Montserrat (sem acentos, `firmware/main/main.c`) por Inter convertida para LVGL com acentos do português.
- [ ] **V1.3** Tela de descanso: hora, data, bateria e Wi-Fi (D11).
- [ ] **V1.4** Telas de estado: ouvindo, pensando, falando, com o texto da resposta (D11).
- [ ] **V1.5** Tela da lista de tarefas, ainda com dados de exemplo (D11).
- [ ] **V1.6** Telas de erro: sem Wi-Fi, falha na IA, limite de gasto atingido.

## Aceite (CP1)
- Cada tela de V1.3 a V1.6 aparece na placa e o usuário a compara com a imagem de referência aprovada.
- Textos com acento ("Você", "Ação") aparecem certos na tela redonda, sem corte nas bordas.
