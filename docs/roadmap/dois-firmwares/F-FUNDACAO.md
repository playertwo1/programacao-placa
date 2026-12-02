# Bloco F — Fundação (comum aos dois firmwares)

Volta ao [índice](../DOIS-FIRMWARES.md). Fonte: [Plano v0.1](PLANO-v0.1.md), seções "Troca em Configurações" e "Como os dois cabem".

## F0 — Núcleo comum e dois alvos
- F0.1 Separar em `firmware/components/bento_core` o que é dos dois: drivers de tela e toque, LVGL e `ui_common`, relógio, `alarms`, `persist`, `sdcard_store`, `net`/`wifi_ui`, `battery`, `nav`, `settings_ui`.
- F0.2 Criar dois alvos, ambos sem voz (D7): `programacao` (o firmware atual sem `ai`/`audio` de conversa: hub, agentes, uso, histórico) e `trabalho` (novo, começa com Tarefas, Alarmes e Configurações). Cada alvo gera seu `.bin` com nome, versão e identificador de produto gravados na imagem (`esp_app_desc`).
- F0.3 O build de uso e o build de teste (R3) continuam existindo para cada alvo.
- **CPF0:** os dois alvos compilam; o `programacao` faz o mesmo que o firmware atual na `COM7` (harness `ping` e telas principais); tamanho dos dois `.bin` e DIRAM registrados.

## F1 — Dados compartilhados
- F1.1 Tarefas, alarmes e configurações em um formato com número de versão, lido pelos dois firmwares; quem não reconhece a versão não grava por cima.
- F1.2 Caches separados (`/data/cache/orbit`, `/data/cache/lumen`); um firmware nunca lê nem migra o cache do outro.
- F1.3 Regra do alarme vencido durante o reinício: toca uma vez no firmware que subir, nunca duas. Marcar "tocado" antes de reiniciar.
- **CPF1:** criar tarefas e alarmes num alvo, gravar o outro alvo pela USB na bancada e conferir tudo igual; alarme vencido durante a troca toca uma vez.

## F2 — Mapa de partições (sem gravar a placa em uso)
- F2.1 Candidato: `nvs` e `phy_init` nos mesmos offsets; `otadata`; `ota_0` 4 MiB (Trabalho) e `ota_1` 4 MiB (Programação); `storage` FAT 7 MiB e `coredump` 512 KiB nos mesmos offsets e tamanhos de hoje. Conferir se FAT e coredump podem ficar no lugar (hoje vêm depois de `factory` de 8 MiB, então o espaço dos apps cabe na mesma faixa).
- F2.2 Gerar o mapa com `gen_esp32part.py`, conferir alinhamento de 64 KiB e que nenhum offset de dado mudou.
- F2.3 Medir os dois `.bin` de uso com `esp_idf_size`; exigir pelo menos 25% de folga em cada slot de 4 MiB (sem voz, D7; a arte da Casa Viva conta no tamanho).
- F2.4 Desligar a atualização automática padrão que grava "o próximo slot": cada slot só é gravado por procedimento explícito pela USB.
- **CPF2:** mapa gerado e comparado com o atual, tabela de tamanhos e folgas registrada.

## F3 — Backup e restauração
- F3.1 Ler a flash inteira (bootloader, tabela, NVS, FAT, app) com `esptool read_flash`, guardar fora do git com SHA-256.
- F3.2 Escrever o procedimento de restauração e prová-lo na placa de uso (não há reserva, D8), só com autorização específica de Rafael registrada aqui antes de cada gravação.
- **CPF3:** restauração feita e hash conferido; autorização registrada com data.

## F4 — Troca, autoteste e retorno
- F4.1 Em Configurações dos dois firmwares: firmware em uso e botão "Trocar para Trabalho/Programação", com confirmação de reinício.
- F4.2 Antes de reiniciar: o outro slot existe, tem imagem válida e identificador de produto esperado; sem alarme tocando, sem gravação, sem alarme nos próximos 2 minutos (D11). Pausar gravações, salvar estado, fechar arquivos. Nunca executar `.bin` do microSD.
- F4.3 `esp_ota_set_boot_partition` e reinício. Com rollback ligado, o novo firmware só chama `esp_ota_mark_app_valid_cancel_rollback` depois que tela, armazenamento e agendador de alarmes passam no autoteste. Wi-Fi, Lumen, Orbit e microSD ausentes não reprovam.
- F4.4 Falha antes da confirmação, ou recuperação: sobe a última imagem confirmada (D10). Restauração USB documentada por slot.
- **CPF4:** 5 ciclos A → B → A só pela tela, com rede e offline; slot inválido recusado antes do reinício; falha simulada volta sozinha; microSD removido, notebook suspenso e corte de energia controlado; tarefas, alarmes e configurações iguais antes e depois.
