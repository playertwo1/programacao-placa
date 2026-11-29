# Bento · assistente de mesa com ESP32-S3

Firmware para a **Waveshare ESP32-S3-Touch-AMOLED-2.16**. A placa reúne conversa por voz, tarefas, alarmes e agenda numa tela de 2,16″. Com o **Lumen** no computador e o app **Segunda Mente** no celular, também mostra cotas de IA, acompanha jobs de Claude Code e Codex e recebe notificações.

<p align="center">
  <img src="docs/design/referencias/v2/descanso/d01-descanso.png" width="240" alt="Descanso com hora, clima e o rosto do Bento até a borda inferior">
  <img src="docs/design/referencias/v2/uso/u02-uso-previsao.png" width="240" alt="Cotas de Claude, Codex e Antigravity exibidas em quadradinhos">
  <img src="docs/design/referencias/v2/agentes/a04-precisa-de-voce.png" width="240" alt="Lista de agentes com um pedido pendente e seu prazo">
</p>

As imagens acima são as **referências visuais aprovadas**, com dados ilustrativos. A navegação v2 já está no firmware. Para ver o que foi exercitado na placa e as validações pendentes, consulte o [roadmap](ROADMAP.md) e a [auditoria de 28/11/2026](docs/roadmap/firmware/AUDITORIA-2026-11-28.md).

[Tour pelas telas](#tour-pelas-telas) · [Como funciona](#como-funciona) · [Compilar e configurar](#compilar-e-configurar) · [Testar pela USB](#testar-pela-usb) · [Hardware e recuperação](#hardware-e-recuperação)

## Tour pelas telas

**Uso ↔ Agentes ↔ Descanso ↔ Tarefas ↔ Alarmes ↔ Agenda**

A placa inicia em **Descanso**. Arraste o dedo para a esquerda para avançar na faixa, ou para a direita para voltar. O gesto é aceito a partir de 90 px no eixo principal e até 80 px no eixo perpendicular. Nas pontas, um sinal breve indica o limite da faixa.

<table>
  <tr>
    <th>Faixa de seis telas</th>
    <th>Do Uso ao Histórico</th>
  </tr>
  <tr>
    <td><img src="docs/design/referencias/v2/nav/n02-faixa.gif" width="300" alt="Navegação do Descanso até Agenda, depois até Uso e de volta ao Descanso"></td>
    <td><img src="docs/design/referencias/v2/nav/n03-uso-historico.gif" width="300" alt="Toque em Claude no painel Uso, seleção de Codex no Histórico e retorno por gesto"></td>
  </tr>
</table>

*Os GIFs demonstram os gestos do desenho aprovado. A duração e a fluidez na placa dependem do firmware e do hardware.*

| Tela | O que dá para fazer |
|---|---|
| **Uso** | Conferir as cotas de 5 horas e da semana em réguas de quadradinhos. Tocar em Claude ou Codex abre o mapa de calor do Histórico. A linha Antigravity é informativa. |
| **Agentes** | Ver o projeto, o estado do job e a atividade. Tocar no cartão abre o detalhe. Um pedido pendente fica no topo, com prazo e acesso ao alerta **Precisa de você**. |
| **Descanso** | Consultar hora, clima e estado da conexão. Tocar na faixa de agentes abre Agentes. Arrastar para baixo abre Configurações. Sustentar o toque no Bento por 2 s abre a Conversa. As notificações aparecem na parte inferior. |
| **Tarefas** | Criar uma tarefa por voz, por exemplo, **“Anota comprar leite”**. A bolinha marca como feita. Tocar no restante do cartão abre o texto e as ações da tarefa. |
| **Alarmes** | Criar e ajustar horários, ligar ou desligar pela bolinha e abrir os detalhes pelo cartão. |
| **Agenda** | Ler os compromissos do dia em uma linha do tempo, com horários à esquerda e cartões à direita. Tocar no cartão abre o evento. |

Nos detalhes, arrastar para a direita volta à tela de origem. No Histórico, a troca entre Claude e Codex é pelo seletor. Listas podem mudar de página na vertical ou por controles próprios.

<p align="center">
  <img src="docs/design/referencias/v2/tarefas/t01-tarefas.png" width="220" alt="Tarefas com bolinha de conclusão e alvo de detalhe em cada cartão">
  <img src="docs/design/referencias/v2/alarmes/al01-alarmes.png" width="220" alt="Lista de alarmes com controles de ligar e desligar">
  <img src="docs/design/referencias/v2/agenda/ag01-agenda.png" width="220" alt="Agenda em linha do tempo, com horários à esquerda e cartões dos eventos à direita">
</p>

### Histórico de agentes

Em **Agentes → Histórico**, consulte os encerramentos confirmados nas últimas 24 horas, com provedor, horário e resultado. O histórico depende de um Lumen compatível. Sem a fonte, a lista Agora continua funcionando e o painel mostra o último histórico que a placa recebeu, quando disponível. [Contrato do histórico](docs/roadmap/mqtt/PROTOCOLO.md#histórico-de-turnos-v1).

### Descanso econômico

Abra **Configurações → Som, brilho e tela → Descanso econômico**. Escolha **10 s**, **20 s**, **30 s** ou **1 min** de inatividade e um dos sete relógios. A primeira configuração usa **Central** e **30 s**. As duas escolhas são persistidas na NVS.

O modo econômico cobre a tela em uso na faixa, reduz o brilho e mostra hora, data, cidade, bateria, Wi-Fi e agentes trabalhando por provedor. Toque na tela ou aperte o botão lateral para voltar à tela anterior. O primeiro toque ou aperto só desperta a interface. Alarmes, notificações e pedidos de agentes podem interromper o modo econômico. [Relógio central](docs/design/referencias/v2/descanso/economia/e01-relogio-central.png) · [Seis estilos adicionais](docs/design/referencias/v2/descanso/economia/relogios/00-comparativo-relogios.png).

### Conversa e pedidos de agentes

Segure o **botão lateral** para falar e solte para enviar. A interface acompanha o ciclo **Ouvindo → Pensando → Falando**. Com a conta provisionada, a placa envia o áudio para transcrição, processa a resposta e toca a fala no alto-falante. O rosto do Bento acompanha o estado da conversa. A memória salva na placa permite recuperar contexto após reiniciar.

Quando chega um pedido de um agente, o **P2 — Precisa de você** aparece sobre a tela em uso. A placa mostra o prazo e oferece as opções permitidas pelo Lumen. A aprovação depende de **can_approve** e, quando o pedido exige, de manter o toque até completar a confirmação. A opção **Deixar no PC** devolve a decisão ao terminal. Silêncio ou vencimento nunca aprovam uma ação. Ao fechar o alerta, a interface volta à origem.

<table>
  <tr>
    <th>Bento em conversa · referência animada</th>
    <th>P2 · captura do firmware</th>
  </tr>
  <tr>
    <td><img src="docs/design/referencias/conversa-bento-falando-e-recolhendo-480.gif" width="240" alt="Bento fala e se recolhe para dar espaço ao histórico da conversa"></td>
    <td><img src="docs/roadmap/vibepulse/capturas/p2-question.png" width="240" alt="Captura de uma pergunta do Claude com opções Aprovar, Negar e Deixar no PC"></td>
  </tr>
</table>

A captura de P2 registra uma etapa do firmware com dados de teste. Consulte o [índice de telas](docs/design/referencias/v2/README.md), a [prancha completa](docs/design/referencias/v2/00-prancha.png) e o [mapa de navegação](docs/design/referencias/v2/nav/n01-mapa.png) para ver todas as variações aprovadas e suas coordenadas para LVGL.

## Como funciona

~~~mermaid
flowchart LR
    placa["Placa ESP32-S3<br/>LVGL, voz e arquivos locais"]
    lumen["Lumen no PC<br/>Agentes, cotas e decisões"]
    app["Segunda Mente no celular<br/>Tarefas e notificações"]
    mqtt["Broker MQTT com TLS"]
    chat["ChatGPT<br/>Transcrição e resposta"]
    relay["Relay Cloudflare<br/>Agenda por ICS"]

    placa <-->|"Sala MQTT"| mqtt
    lumen <-->|"Sala MQTT"| mqtt
    app <-->|"Sala MQTT"| mqtt
    placa <-->|"HTTPS"| chat
    placa <-->|"HTTPS, quando configurado"| relay
    placa -. "Consulta local, quando disponível" .-> lumen
~~~

- **Na placa:** o ESP-IDF inicializa os periféricos. O LVGL 9 renderiza a interface. A NVS guarda configurações; tarefas, alarmes e memória usam o FAT em **/data**. O microSD é usado pelo firmware para cópias e registros conforme configurado.
- **No computador:** o Lumen publica presença, jobs, pedidos, cotas e histórico. A placa usa a rede local quando a fonte LAN está válida e pode receber os dados pelo broker quando a conexão local não está disponível.
- **No celular:** o Segunda Mente compartilha tarefas e publica notificações. Cada tarefa tem um tópico retido próprio. Em conflito, prevalece a atualização com o timestamp mais recente.
- **No MQTT:** cada instalação usa uma sala e uma chave de pareamento. Os conteúdos usam **AES-256-GCM** dentro do transporte TLS. Os tópicos e os estados de presença ficam visíveis ao broker. Trate o QR ou código de pareamento como credencial.
- **Na Internet:** a conversa usa a integração do firmware com a assinatura ChatGPT. A agenda pode vir de um calendário ICS configurado no relay. Relógio, alarmes e tarefas locais continuam úteis sem broker.

O aceite de sincronização entre placa, Lumen e celular tem um roteiro próprio. O firmware e as interfaces aprovadas também descrevem estados que dependem de dados adicionais, como um histórico de jobs concluídos. [Protocolo MQTT](docs/roadmap/mqtt/PROTOCOLO.md) · [Teste ponta a ponta](docs/roadmap/mqtt/Q4-PONTA-A-PONTA.md) · [Etapas de agentes e cotas](docs/roadmap/VIBEPULSE.md).

## Compilar e configurar

Você precisa da **Waveshare ESP32-S3-Touch-AMOLED-2.16**, de um cabo USB de dados, de um ambiente **ESP-IDF 6.1.1** e de uma porta serial disponível. O projeto resolve o BSP Waveshare e o LVGL pelo gerenciador de componentes do ESP-IDF. Os comandos abaixo usam PowerShell e **COM7** como exemplo.

### 1. Preparar e compilar

~~~powershell
. "$HOME\esp\esp-idf-v6.1.1\export.ps1"
Set-Location firmware
idf.py menuconfig
idf.py build
~~~

Em **Rede Wi-Fi**, configure o SSID e a senha, se quiser provisionar a rede no build. A placa também oferece um portal Wi-Fi protegido em **192.168.4.1** na rede **SegundaMente-Placa**. Use as instruções e o QR que a própria placa exibe ao abrir o portal. Mantenha a configuração local e as credenciais fora do Git. [Wi-Fi, portal e agenda](docs/roadmap/assistente-de-voz/V9-RELOGIO.md).

### 2. Gravar o firmware

Escolha o comando pelo estado da placa:

| Estado | Comando a partir de **firmware/** |
|---|---|
| Primeira instalação ou alteração da tabela de partições | Faça backup da flash e dos dados primeiro. Grave o conjunto do projeto com **idf.py -p COM7 -b 921600 flash**. |
| Placa com o firmware próprio e a tabela de partições atual | Use **idf.py -p COM7 -b 921600 app-flash** para atualizar o aplicativo e manter a NVS e **/data**. |

Depois, execute **idf.py -p COM7 monitor**. Feche o monitor com **Ctrl+]** antes de abrir outro utilitário serial. Em uma migração de partições, verifique os offsets e mantenha o backup: o firmware pode inicializar o FAT se a montagem falhar.

### 3. Ativar as integrações que você usa

| Integração | Configuração |
|---|---|
| **Voz** | Siga o provisionamento da conta no guia de conexão. Wi-Fi e sessão válida são necessários para conversar. [Guia de voz](docs/roadmap/assistente-de-voz/V0-CONEXAO.md) |
| **Lumen e celular** | Configure o broker MQTT e abra **Pareamento** na placa. Leia o QR no Segunda Mente e importe o código no Lumen. Revogar a chave exige parear novamente. [Pareamento da placa](docs/roadmap/mqtt/Q1-PLACA.md) |
| **Agenda** | Configure a URL ICS privada no relay e a URL do relay na placa. [Configuração da agenda](docs/roadmap/assistente-de-voz/V9-RELOGIO.md) |
| **Responder aos agentes** | Habilite a integração correspondente no Lumen para instalar os hooks com consentimento. [Fluxo P2](docs/roadmap/vibepulse/P2-NEEDS-YOU.md) |

### Build de teste e build de uso

O **build de teste** inclui harness, telas com dados fixos e autotestes. O **build de uso** desativa essas ferramentas com **APP_DEV_TOOLS=n**. Gere os dois no mesmo checkout mantendo configurações separadas. [Detalhes dos perfis](docs/roadmap/firmware/R3-BUILD-DE-USO.md).

~~~powershell
idf.py build size
idf.py -B build/uso '-DSDKCONFIG=build/uso/sdkconfig.local' '-DSDKCONFIG_DEFAULTS=sdkconfig;sdkconfig.release' build size
~~~

## Testar pela USB

Com o build de teste gravado, instale **pyserial** no ambiente Python e feche o monitor serial. A partir da raiz do repositório:

~~~powershell
python -m pip install pyserial
python tools/harness/harness.py --port COM7 ping
python tools/harness/harness.py --port COM7 ui page 2
python tools/harness/harness.py --port COM7 swipe 400 250 160 250
python tools/harness/harness.py --port COM7 snap tarefas.png
~~~

O exemplo abre o Descanso, simula um gesto para a esquerda e captura a tela de Tarefas. **hub** e **mqtt selftest** exercitam os caminhos de teste correspondentes; **timings**, **tasks** e **memories** ajudam a inspecionar a placa. O código da tela pode ser exercitado pelo harness, enquanto latência de rede, legibilidade, toque e áudio precisam de observação com a placa e os serviços reais. [CLI do harness](tools/harness/harness.py) · [Conferências físicas](docs/roadmap/firmware/R1-CONFERENCIAS.md).

## Hardware e recuperação

| Componente | Identificação |
|---|---|
| **Processador** | ESP32-S3 dual core a 240 MHz, revisão v0.2 na unidade inspecionada |
| **Memória** | 16 MiB de flash e 8 MiB de PSRAM octal |
| **Tela e toque** | AMOLED 2,16″ de 480 × 480, CO5300 via QSPI e toque CST9217 |
| **Áudio** | Saída ES8311 e entrada ES7210 com três microfones |
| **Energia e relógio** | PMU AXP2101, RTC PCF85063A |
| **Conexões** | Wi-Fi, USB Serial/JTAG nativa e microSD |

<details>
<summary><strong>Pinagem usada pelo firmware</strong></summary>

| Interface | GPIO |
|---|---|
| AMOLED QSPI | CS 12 · CLK 38 · D0–D3 4/5/6/7 · RESET 39 |
| I²C | SCL 14 · SDA 15 |
| CST9217 | RESET 40 · interrupção 11 |
| I²S0 | BCLK 9 · MCLK 42 · WS 45 · DOUT 8 · DIN 10 |
| Amplificador | Habilitação 46 |
| microSD, SDMMC de 1 bit | CLK 2 · CMD 1 · D0 3 |
| Botão lateral | Entrada 18 |

</details>

### Partições do firmware próprio

| Partição | Offset | Tamanho | Uso |
|---|---:|---:|---|
| **nvs** | 0x9000 | 24 KiB | Configurações persistentes |
| **phy_init** | 0xF000 | 4 KiB | Inicialização do rádio |
| **factory** | 0x10000 | 8 MiB | Aplicativo |
| **storage** | 0x810000 | 7 MiB | FAT montado em **/data** |
| **coredump** | 0xF10000 | 512 KiB | Pilhas de tarefas do último travamento |

Fonte da tabela: [firmware/partitions.csv](firmware/partitions.csv). Se o LVGL ficar travado por 30 s, o vigia reinicia a placa e o ESP-IDF registra o coredump. Rode **idf.py -p COM7 coredump-info** antes de gravar outra versão, usando o ELF correspondente ao build que travou. [Auditoria e diagnóstico](docs/roadmap/firmware/AUDITORIA-2026-11-28.md).

<details>
<summary><strong>Identificar a placa e restaurar a imagem de fábrica</strong></summary>

A unidade original foi identificada como ESP-Brookesia **v1.0.1-14-ga795c78**, com ESP-IDF v6.1. A imagem integral foi conferida em 26/11/2026. Ela fica fora do Git em **backup/flash-fabrica-16MB.bin**. SHA-256 do arquivo original:

~~~text
DD43282DDB1E011EBBFA69DD644B93F557383A6EFBA7BD24AF841649F4133217
~~~

Com a placa conectada, use **python -m esptool --port COM7 flash-id** para identificar a flash. Para restaurar, confira o hash e faça backup dos dados atuais antes de rodar o comando abaixo. Ele sobrescreve a flash inteira, inclusive as partições atuais da placa.

~~~powershell
python -m esptool --port COM7 --baud 921600 write-flash 0 backup\flash-fabrica-16MB.bin
~~~

</details>

## Onde continuar

| Caminho | O que contém |
|---|---|
| [firmware/main/](firmware/main/) | Interface, áudio, voz, persistência, Wi-Fi, MQTT e integrações |
| [nav.c](firmware/main/nav.c) | Faixa, gestos, retorno dos detalhes e transições |
| [hub.c](firmware/main/hub.c) e [mqtt_link.c](firmware/main/mqtt_link.c) | Seleção da fonte, dados de agentes, cotas, pedidos e troca de mensagens |
| [relay/](relay/) | Worker com as rotas de apoio, incluindo agenda |
| [tools/](tools/) | Harness USB, provisionamento da conta e ferramentas de apoio |
| [Design v2](docs/design/referencias/v2/README.md) | PNGs, mapa, GIFs e medidas da interface |
| [ROADMAP.md](ROADMAP.md) | Estado das etapas, evidências e critérios de aceite |

O trabalho de agentes e cotas usa ideias do [VibePulse](https://github.com/niclasvestlund-YT/vibepulse), com atribuição no código. Para os recursos do personagem, consulte a [licença que acompanha os arquivos do Bento](firmware/main/bento/LICENSE).
