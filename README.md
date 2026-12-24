<p align="center"><img src="docs/imagens/logo.png" width="96" alt="Clawd"></p>

<h1 align="center">Programação Placa</h1>

Firmware **Programação** para a Waveshare ESP32-S3-Touch-AMOLED-2.16, acompanhado de um app de bandeja para Windows que entrega dados de agentes e uso à placa pela rede local.

![ESP32-S3](https://img.shields.io/badge/ESP32--S3-firmware-333333) ![ESP-IDF](https://img.shields.io/badge/ESP--IDF-6.x-E7352C) ![Windows](https://img.shields.io/badge/Windows-10%2F11-0078D4) ![.NET 10](https://img.shields.io/badge/.NET-10-512BD4) ![Python 3.12](https://img.shields.io/badge/Python-3.12-3776AB)

> [!IMPORTANT]
> **Instalar o app da bandeja**
>
> [Baixar instalador para Windows (.exe)](https://github.com/playertwo1/programacao-placa/releases/download/v1.2.0/ProgramacaoPlaca-Setup.exe) · [Ver todas as versões](https://github.com/playertwo1/programacao-placa/releases)
>
> O repositório é privado. Entre no GitHub com uma conta que tenha acesso para baixar o arquivo.
>
> Requisito no PC: **Python 3.12** instalado. O app de bandeja inclui o runtime do .NET.
>
> O instalador configura o app para iniciar com o Windows, cria o atalho **Programação Placa** no Menu Iniciar e inicia o servidor local.

## Visão geral

A placa mostra um painel local de programação e recebe da rede do PC dados de uso e atividade de agentes. O app de bandeja inicia e monitora o tokenserver Python, que publica os endpoints HTTP consumidos pela placa. O firmware deste repositório é independente do firmware Orbit.

### Telas

| Clawd | Agentes | Uso | Configurações |
|---|---|---|---|
| ![Tela Clawd em repouso](docs/imagens/clawd.png) | ![Painel de agentes](docs/imagens/agentes.png) | ![Painel de uso](docs/imagens/uso.png) | ![Tela de configurações](docs/imagens/configuracoes.png) |
| Tela inicial | Agentes ativos, estados e acesso ao histórico | Cotas e ritmo de uso | Ajustes do dispositivo |

As telas de **Agentes** mostram jobs detectados para Claude, Codex e Antigravity. **Uso** apresenta cotas e estado dos dados recebidos. A navegação também inclui Tarefas, Alarmes, Agenda, Notificações e Descanso econômico; algumas fontes dessas telas dependem de serviços ou conexões configurados no firmware.

## Como funciona

```mermaid
flowchart LR
    A[Agentes e dados locais no PC] --> B[App de bandeja Windows]
    B --> C[tokenserver Python :8737]
    C -->|GET /api/agent-status| D[Placa pela LAN]
    C -->|GET /api/tokens| D
    C -->|GET /v1/ping| D
    D -->|POST /api/interaction/:id| C
    D -->|POST /api/panic| C
```

O tokenserver expõe `/api/agent-status` para os estados dos agentes e pedidos pendentes (contrato v2), `/api/tokens` para os dados de uso, `/v1/ping` (também disponível como `/api/ping`) para verificação de conectividade e os endpoints assinados `POST /api/interaction/<id>` e `POST /api/panic` para receber vereditos da placa. Para autenticar as respostas da placa na rede local, salve a chave hexadecimal de 64 caracteres do QR de pareamento (campo `k`) pelo app da bandeja (`%LOCALAPPDATA%\ProgramacaoPlaca\pairing.json`), na variável de ambiente `TOKENSERVER_PAIRING_KEY` (que tem prioridade sobre arquivos locais) ou no arquivo legado `tools/tokenserver/pairing.state.json`. Para que a placa acesse o servidor, ambos precisam estar na rede local e o firewall do PC deve permitir a conexão.

## App da bandeja do Windows

O menu do ícone oferece:

- Estado do servidor e endereço IP/porta da LAN, contagem de agentes e situação do OpenUsage.
- Abrir os dados de agentes e de uso servidos localmente.
- **Reiniciar servidor** ou **Parar/Iniciar servidor**.
- Abrir o log em `%LOCALAPPDATA%\ProgramacaoPlaca\logs\tokenserver.log`.
- Alternar **Iniciar com o Windows**.

O app verifica a resposta do servidor periodicamente e reinicia o processo se ele cair ou deixar de responder. O watchdog respeita a opção **Parar servidor** escolhida pelo usuário. Se o OpenUsage não estiver conectado, o menu indica que o fallback está ativo.

## Configurar a placa

1. Abra o portal de configuração da placa e conecte o celular à rede `Programacao-Placa` (pelo QR code ou senha exibidos na tela). O portal cativo abre automaticamente; se o navegador não abrir sozinho, acesse `http://192.168.4.1` como alternativa.
2. Escolha a mesma rede Wi-Fi local do PC na lista de redes próximas (ou use **Outra rede** para SSID oculto) e informe a senha e o código de 6 dígitos mostrado na tela da placa.
3. Preencha os dois campos do PC com o endereço LAN dele:

   | Campo no portal | Valor |
   |---|---|
   | **Tokenserver PC (U1)** | `http://<IP-do-PC>:8737/api/tokens` |
   | **Ponte Lumen PC (V6)** | `http://<IP-do-PC>:8737` |

   O tokenserver também responde ao `/v1/ping` da ponte. Quando esse ping volta a responder, a placa zera o intervalo entre tentativas e busca os dados na hora. Se o campo apontar para uma ponte desligada (ex.: `:8787`), a placa pode levar até 10 minutos entre tentativas.

4. Salve e confirme que o app da bandeja informa o servidor ativo. Se o IP do PC mudar, atualize a URL salva no portal.

O firmware deriva a rota `/api/agent-status` a partir da URL de uso e consulta `/v1/ping` na URL da ponte. Use o IP do PC na rede local, não `127.0.0.1`, pois esse endereço apontaria para a própria placa.

## Compilar e executar

### Firmware (ESP-IDF)

É necessário ter o ESP-IDF instalado e configurado no terminal. O firmware define `programacao` como produto padrão em `firmware/sdkconfig.defaults`.

```powershell
cd firmware
idf.py set-target esp32s3
idf.py build
```

### Simulador (Windows / MSYS2 UCRT64)

O simulador executa telas e lógica do firmware em uma janela SDL de 480 × 480, usando substitutos de PC para hardware e serviços embarcados. Ele não valida a placa física, toque real, Wi-Fi, memória ou áudio.

Instale MSYS2 e, no terminal UCRT64, os pacotes `gcc`, `cmake`, `ninja`, `SDL2` e `pkgconf` conforme [as instruções do simulador](tools/simulador/README.md#instalar-windows-uma-vez). Então:

```powershell
cd tools/simulador
.\compilar.ps1
.\executar.ps1
```

Para rodar as verificações de cenário existentes:

```powershell
python .\testar_programacao.py
```

## Estrutura do repositório

| Caminho | Conteúdo |
|---|---|
| `firmware/` | Aplicação ESP-IDF e componentes do firmware Programação. |
| `relay/` | Serviço relay para integração remota, com rotas e utilitários relacionados. |
| `tools/tokenserver/` | Servidor Python, detector de agentes, integração local com OpenUsage e hook. |
| `tools/tray/` | App de bandeja Windows em .NET e instalador PowerShell. |
| `tools/simulador/` | Simulador SDL e automação das telas do firmware no PC. |
| `tools/lumen_bridge/` | Ponte local Lumen e utilitários de sincronização. |
| `tools/harness/` | Ferramentas de comunicação e diagnóstico da placa. |

## Solução de problemas

**A placa não mostra dados:**

1. Confirme que o app da bandeja está rodando e que o ícone mostra o servidor ativo (verde).
2. No PC, verifique o endpoint de ping:

   ```powershell
   curl http://127.0.0.1:8737/v1/ping
   ```

3. Confirme que o firewall do Windows permite que `python.exe` receba conexões na rede privada.
4. Verifique se PC e placa estão na mesma LAN e se os dois campos do portal apontam para `http://<IP-do-PC>:8737` (veja [Configurar a placa](#configurar-a-placa)).
5. Se o IP do PC mudou, atualize a URL no portal da placa. Consulte `%LOCALAPPDATA%\ProgramacaoPlaca\logs\tokenserver.log` em caso de falha do servidor.

Se a placa está conectada ao Wi-Fi, mas os dados continuam ausentes, teste também `http://<IP-do-PC>:8737/api/agent-status` no navegador do PC ou de outro dispositivo na LAN.
