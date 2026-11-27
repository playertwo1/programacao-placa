# V12 — Extras

**Estado:** Em andamento (V12.5 implementada com os 4 extras funcionais e validada na `COM7`; decisões de personalização V12.1–V12.4 e teste presencial por voz aguardam o usuário para CP12). **Checkpoint:** CP12. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** os extras do escopo (D12) contam com ferramentas da IA e telas dedicadas (`480x480`), operando já em modo local/demo ou conectados ao PC e ao Home Assistant quando configurados.

**Pré-requisito:** CP11 aprovado.

## Subfases
- [ ] **V12.1** Pendente — decisão do usuário: confirmar entidades definitivas de casa e se usará o Home Assistant (`ha_url` + `ha_token` já disponíveis no portal HTTP).
- [ ] **V12.2** Pendente — decisão do usuário: confirmar se o controle de mídia continuará comandando o player do PC (`/v1/media` + volume local ES8311) ou outro serviço específico.
- [ ] **V12.3** Pendente — decisão do usuário: confirmar se a busca gratuita Wikipedia PT + DuckDuckGo atende ou se deseja provedor pago adicional.
- [ ] **V12.4** Pendente — decisão do usuário: confirmar se prefere memória compartilhada com tag `[Persona]` (atual) ou separação rígida por personagem (`Mochi`, `Sprout`, `Peach`, `Nimbus`).
- [x] **V12.5** Implementação completa dos 4 extras em `firmware/main/extras.{h,c}` + ferramentas em `firmware/main/ai.c` (`pesquisar_web`, `controlar_casa`, `controlar_musica`, `trocar_personagem`) + telas dedicadas `Pesquisa`, `Casa` e `Música`. Validado na `COM7`:
  - `harness.py extras` -> `OK extras test web=1 home=1 music=1 char=1 web_len=511 min_int=21588`.
  - Capturas visuais `v_music.png`, `v_home.png` e `v_web.png` inspecionadas em `480x480`.
  - Regressão CP4 verificada na `COM7`: `harness.py ask "Anota comprar leite"` anotou a tarefa normalmente (`tasks_pend=1`, `min_int=15076`).

## Aceite (CP12)
- Verificado via USB na `COM7`: os 4 extras passam no autoteste real (incluindo consulta HTTPS à Wikipedia PT) e `"Anota comprar leite"` continua funcionando com folga de memória.
- Pendente — validação presencial por voz (3 tentativas seguidas para cada extra escolhido) após fechar V12.1–V12.4.
