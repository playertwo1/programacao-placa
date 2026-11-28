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

### Pinos usados pelo firmware próprio

| Interface | Sinal → GPIO |
|---|---|
| AMOLED CO5300 (QSPI) | CS → 12, SCLK → 38, D0–D3 → 4, 5, 6, 7, RESET → 39 |
| I²C (toque e controle dos periféricos) | SCL → 14, SDA → 15 |
| Toque CST9217 | RESET → 40, interrupção → 11 |
| I²S0 | BCLK → 9, MCLK → 42, WS → 45, DOUT → 8, DIN → 10 |
| Amplificador de áudio | Habilitação → 46 |
| microSD (SDMMC em 1 bit) | CLK → 2, CMD → 1, D0 → 3 |
| Botão lateral | Entrada → 18 |

A pinagem segue o cabeçalho do BSP `waveshare/esp32_s3_touch_amoled_2_16` e o botão lateral está definido em [`main.c`](firmware/main/main.c).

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

Assistente de voz de mesa ("Mochi") feito com ESP-IDF v6.1.1, LVGL 9 e o pacote oficial da Waveshare para a placa (`waveshare/esp32_s3_touch_amoled_2_16`):

- conversa por voz (segurar o botão lateral `GPIO18` ou a tela) com a assinatura do ChatGPT, rosto animado do Mochi;
- tarefas, lembretes, alarmes, clima, memória de conversas, painel de uso Claude/Codex e aprovação de agentes;
- ligação com o PC (Lumen) e o celular (Segunda Mente) por MQTT cifrado — ver [docs/roadmap/MQTT.md](docs/roadmap/MQTT.md);
- dados (tarefas, alarmes, memória) em arquivos na partição `storage` (FAT em `/data`), com cópia no cartão SD;
- testes pela USB com `tools/harness/harness.py` (comandos `!h ...` na `COM7`).

O estado de cada etapa está no [ROADMAP.md](ROADMAP.md).

### Partições do firmware próprio

Mapa gerado a partir de [`firmware/partitions.csv`](firmware/partitions.csv) para a flash de 16 MiB.

| Partição | Tipo / subtipo | Offset | Tamanho | Uso |
|---|---|---|---|---|
| `nvs` | Dados / NVS | `0x9000` | 24 KiB | Configurações persistentes |
| `phy_init` | Dados / PHY | `0xF000` | 4 KiB | Inicialização do rádio |
| `factory` | Aplicativo / Factory | `0x10000` | 8 MiB | Firmware próprio |
| `storage` | Dados / FAT | `0x810000` | 7 MiB | Arquivos em `/data` com nivelamento de desgaste |

### Atualizar o aplicativo e preservar `/data`

Em uma placa que já usa o firmware próprio com a tabela acima, grave só a partição `factory`. O `app-flash` regrava o aplicativo em `0x10000` e preserva `storage` e a NVS.

```powershell
. $HOME\esp\esp-idf-v6.1.1\export.ps1
cd firmware
idf.py build
idf.py -p COM7 -b 921600 app-flash
idf.py -p COM7 monitor
```

Para sair do monitor, pressione `Ctrl+]`. No build de teste padrão, confira os dados antes e depois com `!h tasks` e `!h memories` ou com o harness Python.

Em uma migração da tabela de fábrica ou de outro mapa, faça backup antes de provisionar a nova tabela. O firmware pode inicializar o FAT se a montagem falhar. Preserve o mapa acima nas atualizações e evite `erase-flash` e a restauração de uma imagem integral quando precisar manter os dados atuais.

Para gerar o [build de uso](docs/roadmap/firmware/R3-BUILD-DE-USO.md) em paralelo ao de teste, use uma configuração e um diretório de build separados.

```powershell
idf.py -B build/uso '-DSDKCONFIG=build/uso/sdkconfig.local' '-DSDKCONFIG_DEFAULTS=sdkconfig;sdkconfig.release' build size
```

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

A restauração de fábrica abaixo sobrescreve a flash inteira, inclusive os dados atuais em `/data`. Use a seção de atualização para preservar esses dados.

```powershell
python -m esptool --port COM7 --baud 921600 write-flash 0 backup\flash-fabrica-16MB.bin
```

## Conexão

No Windows a placa aparece como **Dispositivo Serial USB (COM7)**.

Ler dados do chip:

```powershell
python -m esptool --port COM7 flash-id
```
