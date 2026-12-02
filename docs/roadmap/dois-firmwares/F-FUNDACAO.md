# Bloco F — Fundação (comum aos dois firmwares)

Volta ao [índice](../DOIS-FIRMWARES.md). Fonte: [Plano v0.1](PLANO-v0.1.md), seções "Troca em Configurações" e "Como os dois cabem".

## F0 — Núcleo comum e dois alvos
- F0.1 Separar em `firmware/components/bento_core` o que é dos dois: drivers de tela e toque, LVGL e `ui_common`, relógio, `alarms`, `persist`, `sdcard_store`, `net`/`wifi_ui`, `battery`, `nav`, `settings_ui`.
- F0.2 Criar dois alvos, ambos sem voz (D7): `programacao` (o firmware atual sem `ai`/`audio` de conversa: hub, agentes, uso, histórico) e `trabalho` (novo, começa com Tarefas, Alarmes e Configurações). Cada alvo gera seu `.bin` com nome, versão e identificador de produto gravados na imagem (`esp_app_desc`).
- F0.3 O build de uso e o build de teste (R3) continuam existindo para cada alvo.
> **Andamento (02/12/2026):** F0.2 feito com um único componente `main` e chave de produto, sem mover arquivos. `firmware/sdkconfig.trabalho` liga `CONFIG_APP_TRABALHO`: o `main.c` não sobe o assistente de IA nem o MQTT (D7) e abre a tela Trabalho de início. Build real: `idf.py -B build/trabalho -DPRODUTO=trabalho -DSDKCONFIG=build/trabalho/sdkconfig "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.trabalho" build` (e o mesmo com `programacao`). Os dois compilam; o nome do produto (`bento_trabalho` / `bento_programacao`) está na imagem. Tamanhos (código em flash / DIRAM usado): trabalho 1.386.472 B / 139.146 B (40,7%), programação 1.409.264 B / 137.330 B (40,2%); `.bin` 0x1da540 e 0x1e1480, ambos ~1,9 MiB. O código de IA e áudio ainda é linkado nos dois (só não roda); retirá-lo de verdade depende do F0.1. O simulador roda o alvo com `.\compilar.ps1 -Produto trabalho` (abre direto no Trabalho; lateral avança e BOOT volta). Pendente do CPF0: F0.1 (componente `bento_core`) e provar o `programacao` na `COM7` com `ping` e telas principais.
> **F0.1 feito (02/12/2026):** o núcleo está em `firmware/components/bento_core` (ui_common, nav, settings_ui, descanso_eco, tasks_ui, agenda_ui, notif_ui, alarms, persist, sdcard_store, net, battery, audio, util, http_util, crypto_box, fontes Inter e o Bento). O `main` ficou com o que é de produto: `hub`, `ai`, `memory`, `weather`, `extras`, `mqtt_link`, `portal`, `wifi_ui`, `orbit`, `trabalho_ui`, `habitat`, `casa_ui`, `historico_agentes`, `harness` e o `main.c`. O núcleo não conhece nada disso: `produto.h` define os ganchos (fechar telas do produto, abrir Wi-Fi, parear, linhas da tela Conexões, cidade, contagem de agentes) e `main/produto_ganchos.c` os registra no boot. Gancho não registrado não faz nada. Os dois alvos compilam (trabalho 0x1daac0 B; programação 0x1e1bf0 B, DIRAM 137.458 B = 40,2%, sem aumento relevante) e o simulador usa o mesmo layout (`orbit_teste` e `habitat_teste` passam; Descanso e Configurações conferidos por captura). Ainda não rodado na placa: o CPF0 pede o `ping` e as telas principais na `COM7`.
- **CPF0:** os dois alvos compilam; o `programacao` faz o mesmo que o firmware atual na `COM7` (harness `ping` e telas principais); tamanho dos dois `.bin` e DIRAM registrados.

## F1 — Dados compartilhados
- F1.1 Tarefas, alarmes e configurações em um formato com número de versão, lido pelos dois firmwares; quem não reconhece a versão não grava por cima.
- F1.2 Caches separados (`/data/cache/orbit`, `/data/cache/lumen`); um firmware nunca lê nem migra o cache do outro.
- F1.3 Regra do alarme vencido durante o reinício: toca uma vez no firmware que subir, nunca duas. Marcar "tocado" antes de reiniciar.
- **CPF1:** criar tarefas e alarmes num alvo, gravar o outro alvo pela USB na bancada e conferir tudo igual; alarme vencido durante a troca toca uma vez.

> **Andamento F1 (02/12/2026):** F1.1 feito para tarefas e alarmes: os arquivos passam a levar `"v":1` (`PERSIST_FORMATO` em `persist.h`). Arquivo com versão maior é lido, mas o firmware não grava por cima (log "leitura só"). Provado no simulador: `alarms.json` com `"v":2` ficou byte a byte igual depois de criar um alarme; com `"v":1` voltou a gravar. Configurações ficam no NVS e ainda não têm versão. F1.2: o cache do Orbit já é `cache-orbit`; o do Habitat nasce como `cache-habitat` (H1.3) e o do Lumen (`max-tracker`) continua como está, cada firmware só lê o seu. F1.3 (alarme vencido na troca) depende do F4 e de teste na placa.

## F2 — Mapa de partições (sem gravar a placa em uso)
- F2.1 Candidato: `nvs` e `phy_init` nos mesmos offsets; `otadata`; `ota_0` 4 MiB (Trabalho) e `ota_1` 4 MiB (Programação); `storage` FAT 7 MiB e `coredump` 512 KiB nos mesmos offsets e tamanhos de hoje. Conferir se FAT e coredump podem ficar no lugar (hoje vêm depois de `factory` de 8 MiB, então o espaço dos apps cabe na mesma faixa).
- F2.2 Gerar o mapa com `gen_esp32part.py`, conferir alinhamento de 64 KiB e que nenhum offset de dado mudou.
- F2.3 Medir os dois `.bin` de uso com `esp_idf_size`; exigir pelo menos 25% de folga em cada slot de 4 MiB (sem voz, D7; a arte da Casa Viva conta no tamanho).
- F2.4 Desligar a atualização automática padrão que grava "o próximo slot": cada slot só é gravado por procedimento explícito pela USB.
- **CPF2:** mapa gerado e comparado com o atual, tabela de tamanhos e folgas registrada.

> **Andamento F2 (02/12/2026):** mapa candidato em `firmware/partitions-dois-firmwares.csv` (`nvs`, `phy_init`, `storage` e `coredump` nos mesmos offsets e tamanhos de hoje; `otadata` 8 KiB em 0x10000; `ota_0` 0x20000 e `ota_1` 0x410000, cada um com 0x3F0000 = 4032 KiB). Gerado e relido com `gen_esp32part.py` sem erro; alinhamento de 64 KiB conferido. Folga medida: trabalho 52,9% e programação 52,3% do slot (mínimo exigido 25%). `firmware/sdkconfig.particoes` aponta o build para esse mapa; o `partitions.csv` atual não mudou e nada foi gravado na placa. O build de teste com o mapa novo está em `build/ota-trabalho`. F2.4: nenhum código atual faz OTA automático; só o procedimento explícito do F4 gravará um slot.

## F3 — Backup e restauração
- F3.1 Ler a flash inteira (bootloader, tabela, NVS, FAT, app) com `esptool read_flash`, guardar fora do git com SHA-256.
- F3.2 Escrever o procedimento de restauração e prová-lo na placa de uso (não há reserva, D8), só com autorização específica de Rafael registrada aqui antes de cada gravação.
- **CPF3:** restauração feita e hash conferido; autorização registrada com data.

> **Autorização (02/12/2026):** Rafael pediu na conversa: "salve o firmware atual da placa como backup e pode instalar o do orbit". Vale para UMA gravação: ler a flash inteira (backup) e gravar só o app `bento_trabalho.bin` em `0x10000`, sem mexer em bootloader, tabela de partições, NVS nem FAT. Script: `tools/gravar/backup-e-gravar-trabalho.ps1`. **Estado: NOT_RUN** (a placa não estava na USB; não havia `COM7`). Backup e hash serão registrados aqui quando rodar.

## F4 — Troca, autoteste e retorno
- F4.1 Em Configurações dos dois firmwares: firmware em uso e botão "Trocar para Trabalho/Programação", com confirmação de reinício.
- F4.2 Antes de reiniciar: o outro slot existe, tem imagem válida e identificador de produto esperado; sem alarme tocando, sem gravação, sem alarme nos próximos 2 minutos (D11). Pausar gravações, salvar estado, fechar arquivos. Nunca executar `.bin` do microSD.
- F4.3 `esp_ota_set_boot_partition` e reinício. Com rollback ligado, o novo firmware só chama `esp_ota_mark_app_valid_cancel_rollback` depois que tela, armazenamento e agendador de alarmes passam no autoteste. Wi-Fi, Lumen, Orbit e microSD ausentes não reprovam.
- F4.4 Falha antes da confirmação, ou recuperação: sobe a última imagem confirmada (D10). Restauração USB documentada por slot.
- **CPF4:** 5 ciclos A → B → A só pela tela, com rede e offline; slot inválido recusado antes do reinício; falha simulada volta sozinha; microSD removido, notebook suspenso e corte de energia controlado; tarefas, alarmes e configurações iguais antes e depois.
