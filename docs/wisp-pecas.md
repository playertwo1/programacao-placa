# Peças aproveitadas do Wisp

[Wisp](https://github.com/ShouChenICU/Wisp) (Apache-2.0, ShouChen) é um assistente em C++20 que já roda nesta mesma placa (`boards/waveshare_esp32_s3_touch_amoled_2_16`). Decidimos não trocar de firmware: só trazer ideias e conhecimento da placa. Estudado em 27/11/2026, versão 0.8.0.

Nenhum código foi copiado. As ideias foram reescritas em C no nosso firmware.

## Já no firmware

| Peça | Onde | Como testar |
|---|---|---|
| Pré-roll do microfone: a gravação começa com os 500 ms antes do aperto, para não cortar a primeira palavra. O toque mínimo (300 ms) conta só o tempo segurado. | `firmware/main/audio.c` (`PREROLL_SAMPLES`), `main.c` (`on_recorded`) | `!rec test` pela COM7 deve responder `preroll_ms=500` (validado em 27/11/2026: 3 de 3) |

## Conhecimento da placa, para quando precisar

Tirado de `docs/hardware/waveshare_esp32_s3_touch_amoled_2_16.md` do Wisp:

- **Borda arredondada real:** raio de ~70 px, não os 40 da documentação da Waveshare. A área segura fica de 24 a 455 nos dois eixos.
- **Atualização parcial da tela:** as áreas precisam de alinhamento a 2 px.
- **Apagar a tela:** use os comandos padrão do painel (`0x28` DISPOFF + `0x10` SLPIN; para acordar, `0x11` + 120 ms + `0x29`) via `esp_lcd_panel_io_tx_param()`. Não use `esp_lcd_panel_disp_sleep()`: com o RST ligado no GPIO39, o driver do CO5300 entra em sono profundo, reinicia o painel e leva ~1,4 s para acordar, mostrando lixo na tela.
- **XIP e gravação na flash:** com `CONFIG_SPIRAM_XIP_FROM_PSRAM=y` (nosso caso), ler uma partição mapeada com `esp_partition_mmap` enquanto a flash é gravada devolve 0xFF. Hoje não nos afeta, porque não mapeamos partições nem usamos OTA. Se um dia usarmos, ligue `CONFIG_SPI_FLASH_AUTO_SUSPEND=y`; a flash XMC 0x204018 desta placa suporta.
- **Botão PWR:** o GPIO16 fica alto enquanto o botão está apertado. Segurar vários segundos desliga a placa pelo hardware do AXP2101.
- **AXP2101:** não mude tensão nem liga/desliga de nenhuma linha de energia na inicialização.
- **Gestos a partir da borda:** o CST9217 informa o centro do dedo, então o primeiro ponto chega em y=9–26. Uma faixa de borda precisa de ~38 px.

## Candidatas para depois

Cada uma é uma decisão de produto:

- tag `<say>`: a frase falada separada do detalhe que vai só para a tela (`components/wisp_voice/src/say_parser.cpp`);
- player de MP3 do cartão com `espressif/esp_audio_codec` (`components/wisp_port_esp/media/`);
- cliente MCP por HTTP (`components/wisp_net/src/mcp_client.cpp`);
- apps em Lua criados pelo agente (`components/wisp_scene/`, ~22 mil linhas presas ao núcleo do Wisp): seria praticamente adotar a arquitetura dele.
