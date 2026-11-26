# esp32-s3-amoled-2-16

Projetos e firmware para a placa **Waveshare ESP32-S3-Touch-AMOLED-2.16**.

## Hardware (lido da própria placa)

Dados obtidos com `esptool` e com o log de boot da porta serial.

| Item | Valor |
|---|---|
| Chip | ESP32-S3 (QFN56), revisão v0.2, dual core 240 MHz |
| Rádio | Wi-Fi + Bluetooth 5 (LE) |
| Flash | 16 MB (QIO, 80 MHz) |
| PSRAM | 8 MB octal (AP, 3,3 V) |
| Tela | AMOLED 480×480, controlador CO5300 (SPI) |
| Toque | CST9217 (I2C, endereço 0xB4 no log) |
| Áudio | codec de saída ES8311 + ADC de microfone ES7210 (3 microfones, TDM) |
| Energia | PMU AXP2101 |
| RTC | PCF85063A |
| USB | USB-Serial/JTAG nativo (VID 303A, PID 1001) |

### Pinos de áudio vistos no log

I2S0: WS = GPIO45, BCLK = GPIO9, DOUT = GPIO8, DIN = GPIO10. Amplificador (PA) em GPIO46.

## Firmware de fábrica

- Projeto: `esp32-s3-touch-amoled-2-16-broo` (ESP-Brookesia), versão `v1.0.1-14-ga795c78`
- ESP-IDF v6.1
- Tabela de partições:

| Nome | Tipo | Offset | Tamanho |
|---|---|---|---|
| nvsfactory | nvs | 0x009000 | 200 KB |
| nvs | nvs | 0x03B000 | 840 KB |
| otadata | ota | 0x10D000 | 8 KB |
| phy_init | phy | 0x10F000 | 4 KB |
| model | dados (0x82) | 0x110000 | 960 KB |
| factory | app | 0x200000 | 8 MB |
| storage | dados (0x82) | 0xA00000 | 6 MB |

## Firmware próprio (`firmware/`)

Firmware base feito com ESP-IDF v6.1.1, LVGL 9 e o pacote oficial da Waveshare para a placa (`waveshare/esp32_s3_touch_amoled_2_16`). Na tela redonda mostra:

- relógio e data (horário de Brasília, acertado pela internet);
- estado do Wi-Fi e o IP;
- bateria: porcentagem, tensão e se está carregando (lido direto do AXP2101);
- medidor de volume do microfone (barra);
- botão **Bipe**: toca um tom de 880 Hz no alto-falante;
- botão **Gravar**: grava 3 s do microfone e toca de volta.

Áudio: 22050 Hz, mono, 16 bits (padrão do pacote da placa), ES8311 na saída e ES7210 na entrada, código em `firmware/main/audio.c`.

Testado na placa em 26/11/2026: tela, toque, leitura da bateria, conexão Wi-Fi (rede 2,4 GHz), hora pela internet, bipe, medidor e gravação com reprodução funcionando. Com uma rede inexistente o Wi-Fi tenta reconectar sem travar.

### Compilar e gravar

```powershell
. $HOME\esp\esp-idf-v6.1.1\export.ps1
```

```powershell
cd firmware
```

```powershell
idf.py -p COM7 -b 921600 build flash monitor
```

Para sair do `monitor`: `Ctrl+]`.

### Configurar o Wi-Fi

```powershell
idf.py menuconfig
```

Entre em **Rede Wi-Fi**, preencha nome e senha, salve e grave de novo. Os dados ficam em `firmware/sdkconfig`, que está fora do git. Com o nome vazio o Wi-Fi fica desligado.

## Backup do firmware de fábrica

Cópia da flash inteira, feita em 26/11/2026 antes de qualquer gravação e conferida contra a placa (`verify-flash`):

- Arquivo local: `backup/flash-fabrica-16MB.bin` (16 MB; fica fora do git, `*.bin` está no `.gitignore`)
- SHA256: `DD43282DDB1E011EBBFA69DD644B93F557383A6EFBA7BD24AF841649F4133217`
- Cópia no Google Drive (zip com o `.bin` dentro, 6,6 MB): [pasta esp32-s3-amoled-2-16](https://drive.google.com/drive/folders/1DD-trnKRvFtmTfTKoJPYJws0xRUZibnh), arquivo [flash-fabrica-16MB.zip](https://drive.google.com/file/d/139-a-XzcF8yHZcq3U8Gj1_l4bBiBu5hn/view)

Para voltar ao firmware de fábrica:

```powershell
python -m esptool --port COM7 --baud 921600 write-flash 0 backup\flash-fabrica-16MB.bin
```

## Conexão

No Windows a placa aparece como **Dispositivo Serial USB (COM7)**.

Ler dados do chip:

```powershell
python -m esptool --port COM7 flash-id
```
