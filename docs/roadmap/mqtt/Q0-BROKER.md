# Q0 — Broker

**Estado:** Não iniciada. **Checkpoint:** CPQ0. **Índice:** [MQTT](../MQTT.md).

**Resultado:** existe um broker MQTT com TLS na nuvem, com credenciais para placa, Lumen e celular, e o PC consegue publicar e assinar num tópico de teste.

**Pré-requisito:** nenhum.

## Subfases
- [ ] **Q0.1** Decidir o broker: HiveMQ Cloud Serverless ou EMQX Serverless (plano grátis, TLS na porta 8883, várias credenciais). Registrar a escolha aqui.
- [ ] **Q0.2** Criar a conta e o cluster (feito pelo usuário: conta e senhas são dele).
- [ ] **Q0.3** Criar três credenciais: `placa`, `lumen`, `celular`. Se o plano permitir ACL, restringir cada uma a `sm/#`.
- [ ] **Q0.4** Testar no PC com MQTTX ou `mosquitto_sub`/`mosquitto_pub` sobre TLS: assinar `sm/teste/#`, publicar `sm/teste/oi` e receber.
- [ ] **Q0.5** Guardar host, porta e credenciais só no gerenciador de senhas e no `sdkconfig` local (fora do git).

## Aceite (CPQ0)
- Uma mensagem publicada com a credencial `lumen` chega a um assinante com a credencial `celular` em menos de 2 s.
- Conexão sem TLS (porta 1883) recusada ou desativada.
- Nenhuma credencial em arquivo versionado.
