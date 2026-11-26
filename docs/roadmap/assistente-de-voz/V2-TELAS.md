# V2 — Telas e personagem

**Estado:** Em andamento (V2.1–V2.3 feitas; V2.4 aguardando escolha do personagem). **Checkpoint:** CP2. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** todas as telas do assistente existem na placa quadrada 480×480 no estilo Segunda Mente (fundo preto puro, texto marfim, âmbar só no que importa), com acentos em português e o personagem animado como rosto do assistente (D30).

**Pré-requisito:** CP1 aprovado.

## Subfases
- [x] **V2.1** Gerar as imagens de referência com o Codex e salvar em `docs/design/referencias/`. Evidência: 18 telas 480×480 + prancha no commit d7eb30e, aprovadas em 26/11/2026. **A tela é quadrada (D18); as referências foram feitas em círculo e precisam ser refeitas para 480×480 quadrado, já com o personagem.**
- [x] **V2.2** Ferramentas de teste na placa, com a ideia do esp-harness (D20): comando pela USB para tirar foto da tela e simular toque. Evidência: `firmware/main/harness.c` (pilha e captura RLE16 na PSRAM, sem reset ao abrir a `COM7`) + `tools/harness/harness.py` (`--self-test` OK); testado na placa em 26/11/2026 com `ping`, `snap` (480×480 com FNV-1a), `tap`, `swipe`, `ask` e `sd`. Após alívio de SRAM interna (`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=2048`, pilha de `audio_task` e buffers na PSRAM), mediu `free_int=77359 min_int=36168` em repouso e `min_int=32780` sob upload TLS + streaming SSE + `snap` simultâneos; leitor SDMMC testado (`!sd` detectou o cartão fisicamente, sem partição FAT válida: `FR_NO_FILESYSTEM`).
- [x] **V2.3** Trocar a fonte Montserrat (sem acentos, `firmware/main/main.c`) por Inter convertida para LVGL com acentos do português. Evidência: `firmware/main/fonts/font_inter_{20,24,36,80}.c` (Inter v4.1 + FontAwesome, `strip_accents()` removido de `main.c`, acentos restaurados em `main.c`/`ai.c`/`wifi_ui.c`), validado na `COM7` com `ask` + `snap` exibindo `"Você, Ação, Sábado, Coração e Café."` sem cortes.
- [ ] **V2.4** Portar os quatro personagens do mochi (MIT) para o firmware e mostrá-los animando na placa; o usuário escolhe um ou pede um próprio no estilo Segunda Mente (Decidir vendo, D30). Em aberto na placa: `firmware/main/mochi/` (`Mochi`, `Sprout`, `Peach`, `Nimbus`) com mostruário em `mochi_ui.cpp` (`240×240` RGB565 na PSRAM, `free_int=71015 min_int=32060`), aguardando escolha do usuário.
- [ ] **V2.5** Tela de descanso: hora, data, bateria, Wi-Fi e o personagem dormindo (D11, D30).
- [ ] **V2.6** Telas de estado com o personagem: ouvindo, pensando, falando, com o texto da resposta embaixo (D11, D23, D30).
- [ ] **V2.7** Tela da lista de tarefas (com mais de 3 tarefas, rolando) e telas de erro: sem Wi-Fi, falha na IA, limite atingido.
- [ ] **V2.8** Navegação: voltar ao descanso depois da resposta e por toque.

## Aceite (CP2)
- Cada tela de V2.5 a V2.7 aparece na placa e o usuário a compara com a referência quadrada aprovada.
- Textos com acento ("Você", "Ação") aparecem certos, sem corte nas bordas.
- O personagem escolhido anima nos estados ouvindo, pensando, falando e dormindo.
