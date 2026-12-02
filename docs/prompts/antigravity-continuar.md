# Prompt para continuar no Antigravity

Copie o bloco abaixo como primeira mensagem no Antigravity, com a pasta `C:\Users\notefael\projetos\esp32-s3-amoled-2-16` aberta.

```text
Você vai continuar um projeto de firmware que já está em andamento. Fale comigo em português do Brasil, sem jargão desnecessário.

## O projeto
Firmware próprio para a placa Waveshare ESP32-S3-Touch-AMOLED-2.16 (ESP32-S3, 16 MB de flash, 8 MB de PSRAM, tela AMOLED QUADRADA 480×480 com toque, microfones ES7210, alto-falante ES8311, bateria AXP2101). A placa fica na minha mesa e vai ser um assistente de voz, e depois uma central da mesa.
- Repositório: este (GitHub playertwo1/esp32-s3-amoled-2-16, privado). Commits vão direto no main.
- Firmware em `firmware/` (ESP-IDF v6.1.1 em `C:\Users\notefael\esp\esp-idf-v6.1.1`, LVGL 9, BSP waveshare/esp32_s3_touch_amoled_2_16).
- Placa na porta COM7. Para compilar/gravar no PowerShell: `. $HOME\esp\esp-idf-v6.1.1\export.ps1` e depois `idf.py build` / `idf.py -p COM7 flash` dentro de `firmware/`.

## Antes de qualquer coisa, leia (e só isto)
1. `docs/roadmap/ASSISTENTE-DE-VOZ.md` — índice das fases (V0 a V12) e as regras da etapa.
2. O arquivo da fase atual: `docs/roadmap/assistente-de-voz/V2-TELAS.md`.
3. As decisões citadas pelo número (D1 a D41) estão em `docs/questionario/2026-11-26-assistente-de-voz.md` (D1–D18) e `docs/questionario/2026-11-26-revisao-referencias.md` (D19–D41). Leia só as que a fase cita.
Não leia as outras fases para trabalhar; o índice basta.

## Onde paramos (26/11/2026)
- V0 concluída: a placa grava, transcreve e responde em texto pela minha assinatura do ChatGPT (OAuth, token na flash da placa, `firmware/main/ai.c`), com Wi-Fi de várias redes e tela para escolher a rede (`net.c`, `wifi_ui.c`). Os buffers de desenho da tela ficam na memória interna com DMA (`main.c`, `use_internal_draw_buffers`) para a tela não falhar durante o TLS.
- V1 concluída com resultado "bloqueado": o chatgpt.com recusa chamadas vindas da Cloudflare, então o token do ChatGPT CONTINUA NA PLACA (D41). O Worker `relay/` segue no ar só com a chave da placa, para usos futuros (ponte com o Lumen, agenda).
- Próxima fase: V2 — telas quadradas no estilo Segunda Mente com um personagem animado (biblioteca bento, MIT) como rosto do assistente. Comece pela V2.2 (ferramentas de teste pela USB, ideia do esp-harness) ou V2.3 (fonte Inter com acentos), o que eu escolher.
- Há outra etapa paralela, "Painel de uso" (`docs/roadmap/PAINEL-DE-USO.md`), cuidada por outra sessão; não mexa nela sem eu pedir.
- Ponto de atenção: no pior momento de uma pergunta à IA a memória interna livre chegou a ~7,9 KB. Qualquer coisa nova que use memória interna (Bluetooth, buffers, tarefas) precisa medir isso no log.
- Talvez existam commits locais ainda sem push (confira com `git status -sb`); pergunte antes de dar push.

## Regras
- Nunca coloque token, senha ou rede Wi-Fi no git nem no log. Eles ficam em `firmware/sdkconfig` (fora do git), na flash da placa, em `tools/chatgpt_oauth/auth.json` ou `tools/relay/segredo.json` (ambos fora do git). Não imprima o conteúdo desses arquivos.
- A tela é quadrada, não redonda. As imagens em `docs/design/referencias/` foram feitas redondas e precisam ser refeitas para 480×480 quadrado.
- Uma subfase só é marcada `[x]` no arquivo da fase com evidência de agora (comando, número do log, commit). Ao fechar um checkpoint, atualize o estado no índice, no arquivo da fase e a linha em `ROADMAP.md`, e faça um commit no main.
- Eu testo na placa antes de fechar cada checkpoint. Quando precisar que eu toque em algo, diga exatamente o que fazer e depois leia o log da serial (COM7, 115200).
- Decisão de produto (aparência, comportamento, prioridade, risco) é minha: pergunte com 2 a 3 opções e a sua recomendação. Detalhe técnico reversível você decide e me conta em uma linha.
- Não contorne proteções de terceiros (bloqueio de robôs, CAPTCHA). Peça confirmação antes de apagar dados, publicar algo ou dar push.
- Faça a menor mudança que resolve. Não reescreva módulos que funcionam.

Comece me dizendo em 3 a 5 linhas o que entendeu da fase V2 e qual subfase propõe fazer primeiro.
```
