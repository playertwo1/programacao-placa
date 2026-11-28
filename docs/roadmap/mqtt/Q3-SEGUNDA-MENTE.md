# Q3 — Segunda Mente (app Android)

**Estado:** Implementada; CPQ3 real aguarda broker. **Checkpoint:** CPQ3. **Índice:** [MQTT](../MQTT.md).

**Resultado:** o app `segundamente` sincroniza tarefas com a placa e o Lumen e envia notificações do celular pelo MQTT; todo o código de BLE da placa sai do app.

**Pré-requisito:** CPQ1 aprovado.

Roadmap detalhado no próprio app: `segundamente/docs/roadmap/F17-placa-por-mqtt.md` (F17, decisão D-082).

Mapa atual (27/11): `lib/data/services/esp32_ble_bridge_service.dart`, `lib/ui/esp32/` (tela e view model), Kotlin `Esp32BleManager.kt`, `channels/Esp32BleChannelHandler.kt`, `Esp32NotificationListenerService.kt`, registro em `channels/ChannelRegistrar.kt:30`, permissões BLUETOOTH no manifest, tile `esp32-board-settings` em `settings_page.dart`. As tarefas já usam o `SyncEnvelope` v1 do `todo_sync_service.dart`.

## Subfases
- [x] **Q3.1** Decidir o pacote MQTT (`mqtt_client`, Dart puro com TLS) e o leitor de QR (`mobile_scanner` ou o que o app já tiver). *(segundamente: `9bc9cd22`)*
- [x] **Q3.2** Serviço `Esp32MqttService`: lê o QR `sm-mqtt`, guarda tudo no `SecretStorage`, conecta com presença `celular` e LWT, AES-GCM com `pointycastle` (já no app). *(segundamente: `5c58401b`)*
- [x] **Q3.3** Tarefas: transporte MQTT para o `SyncEnvelope` do `TodoSyncService` (um tópico retido por tarefa; payload vazio quando `deletedAt` existe), com a regra do maior `updated_at`. *(segundamente: `c2f605d3`)*
- [x] **Q3.4** Notificações: manter `Esp32NotificationListenerService.kt` e o filtro de apps; trocar o destino do canal BLE pela publicação em `sm/<sala>/notif`, com fila curta (5 min) se estiver sem rede. *(segundamente: `19718f72`)*
- [x] **Q3.5** Tela da placa: só QR, estado (presença da placa) e apps permitidos. Sai a configuração de Wi-Fi, senha, cidade e personagem (o portal da placa faz isso). *(segundamente: `6ad419f9`)*
- [x] **Q3.6** Remover: `esp32_ble_bridge_service.dart`, `Esp32BleManager.kt`, `Esp32BleChannelHandler.kt` e o registro no `ChannelRegistrar`, as permissões BLUETOOTH do manifest, a lista `kEsp32CharacterNames`, a chave segura `esp32_ble_key_v1` e as preferências `esp32_pending_sync_tasks` (limpar na primeira abertura). *(segundamente: `e529c5d1`)*
- [x] **Q3.7** Testes: trocar os 10 testes de BLE por testes do serviço MQTT com transporte falso (QR inválido, cifra ida e volta, tarefa, apagar, notificação filtrada). *(segundamente: `e6838ff8`)*

## Aceite (CPQ3)
- Notificação de WhatsApp no S25 aparece na placa em menos de 3 s, com a placa e o celular em redes diferentes.
- Tarefa concluída no app aparece concluída na placa e no Lumen.
- `flutter test` verde; nenhuma permissão BLUETOOTH no APK (`aapt dump permissions`).
