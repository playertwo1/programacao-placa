# V3 — Conversa

**Estado:** Em andamento (V3.1–V3.4 implementadas e validadas na placa; aguardando 10 falas reais do usuário na V3.5 / CP3). **Checkpoint:** CP3. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** segurando o botão lateral ou o dedo na tela, o usuário fala em português do Brasil; ao soltar, a placa responde mostrando o progresso com o personagem e o texto aparecendo aos poucos.

**Pré-requisito:** CP2 aprovado.

## Subfases
- [x] **V3.1** Segurar para falar: botão lateral (verificar o pino no esquema da Waveshare; o esp32-pager usa GPIO18, ativo em nível baixo) ou dedo na tela; soltar encerra a gravação (D24). Evidência: esquema oficial da Waveshare confirma `GPIO18` como botão de usuário ativo em nível baixo; configurado com pull-up interno em `firmware/main/main.c` (`gpio18=1` em `!state`) + toque contínuo com `lv_indev_wait_release` e filtro de toque curto (`< 300 ms`: `tap 161 422 120` -> `rec_ms=140`, aviso na tela).
- [x] **V3.2** Gravar enquanto segura, sem limite fixo de 4 s, com um teto de segurança. Evidência: `firmware/main/audio.c` (`RECORD_MAX_SECS=30`, buffer PSRAM ~1,26 MB, `audio_record_start`/`audio_record_stop`); validação na COM7 segurou 5,2 s (`OK tap 161 422 5200` -> `rec_ms=5220`, `ai=2` `AI_TRANSCRIBING`).
- [x] **V3.3** Mostrar o texto da resposta enquanto chega, com o personagem falando (D23, D30). Evidência: `AI_SPEAKING` em `firmware/main/ai.c` e `VIEW_SPEAKING` com scroll automático, botão `"Segure p/ falar"` e animação `MOCHI_FACE_SPEAKING` -> `MOCHI_FACE_CALM` em `firmware/main/main.c` + `mochi_ui.cpp`; validação via `harness.py ask` com resposta completa em tela e `min_int=28388` bytes.
- [x] **V3.4** Instrução de idioma e tom: português do Brasil, 1 a 3 frases (D8, D9). Evidência: `build_request()` em `firmware/main/ai.c` injeta a persona selecionada (`mochi_character_name`) pedindo pt-BR simpático/direto em 1 a 3 frases sem markdown; verificado na placa (`"Sou o Mochi, seu assistente de voz. Agora são 22h..."`).
- [ ] **V3.5** Medir no log o tempo do fim da fala até o primeiro texto, em 10 tentativas, só para referência (D23). (Instrumentado em `ai_timings_get()` + comando `timings` do harness; aguardando as 10 falas reais do usuário na placa).

## Aceite (CP3)
- 10 conversas seguidas segurando para falar, sem frase cortada e sem travar.
- A tela mostra ouvindo, pensando e o texto chegando em todas.
- Tempos das 10 tentativas registrados neste arquivo (sem meta, D23).
