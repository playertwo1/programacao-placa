# Programação Placa (`programacao-placa`)

Firmware dedicado ao produto **Programação (Clawd, Uso, Agentes e Histórico)** para a placa **Waveshare ESP32-S3-Touch-AMOLED-2.16**.

> Repositório separado de `esp32-s3-amoled-2-16` para manter o firmware de **Programação** totalmente independente do firmware do **Orbit (`orbit-placa`)**.

## Telas e recursos

- **Clawd**: tela inicial animada acompanhando o estado dos agentes de programação.
- **Uso e Agentes**: cotas de IA, jobs ativos, pedidos pendentes e histórico de turnos (via Lumen / MQTT / Relay).
- **Tarefas**, **Alarmes**, **Agenda**, **Notificações**, **Descanso econômico** e **Configurações** (via `firmware/components/bento_core`).

## Compilar e testar localmente

### Simulador (Windows / MSYS2 UCRT64)

```powershell
cd tools/simulador
.\compilar.ps1
python .\testar_programacao.py
```

### Firmware (ESP-IDF)

O alvo padrão deste repositório já é `programacao` (`CONFIG_APP_PROGRAMACAO=y` em `firmware/sdkconfig.defaults`):

```powershell
cd firmware
idf.py set-target esp32s3
idf.py build
```
