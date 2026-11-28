# Q0 — Broker

**Estado:** Concluída 28/11 (Q0.3 alterada para uma credencial). Atualizado em 28/11/2026. **Checkpoint:** CPQ0. **Índice:** [MQTT](../MQTT.md).

**Resultado:** existe um broker MQTT com TLS na nuvem, com credenciais para placa, Lumen e celular, e o PC consegue publicar e assinar num tópico de teste.

**Pré-requisito:** nenhum.

## Subfases
- [x] **Q0.1** Decidir o broker: HiveMQ Cloud Serverless ou EMQX Serverless (plano grátis, TLS na porta 8883, várias credenciais). Registrar a escolha aqui.
  - **Escolha (28/11):** EMQX Serverless, região AWS eu-central-1.
  - **Cota grátis por mês:** 1 milhão de minutos de sessão, 1 GB de tráfego, 1 milhão de ações de regra.
  - **Teto de gasto US$ 0:** se a cota acabar, o broker é suspenso em vez de cobrar.
  - **Portas:** só TLS (8883 e 8084).
  - **Certificado:** DigiCert Global Root G2, TLS 1.3, válido até fevereiro de 2027. A placa (pacote de certificados do ESP-IDF) e o Lumen (`webpki-roots`) já o reconhecem.
  - **Por que não o HiveMQ:** o pacote grátis "Lab" é instalado e operado por conta própria, não é um broker hospedado.
  - **Risco:** a cota de 1 GB pode ficar apertada se `pc/agentes/status` for publicado 1 vez por segundo por muitas horas. Medir na L11.5.
- [x] **Q0.2** Criar a conta e o cluster (feito pelo usuário: conta e senhas são dele). *(28/11: deployment `mochi` em Running)*
- [~] **Q0.3** Criar três credenciais: `placa`, `lumen`, `celular`. Se o plano permitir ACL, restringir cada uma a `sm/#`.
  - **Alterada:** uma credencial só, `mochi`. O QR de pareamento (`{"t":"sm-mqtt",...,"u","p",...}`) leva a credencial da própria placa, então o Lumen e o celular usam a mesma.
  - **Isolamento:** vem da sala e da chave AES-GCM de cada sala, não do usuário.
  - **Pendente (opcional):** ACL limitando `mochi` a `sm/#` em Access Control → Authorization.
- [x] **Q0.4** Testar no PC com MQTTX ou `mosquitto_sub`/`mosquitto_pub` sobre TLS: assinar `sm/teste/#`, publicar `sm/teste/oi` e receber.
  - **28/11, conexão pela placa** (COM7, gravada com `!h mqtt set` sem a senha aparecer):
    - `!h mqtt` → `connected=1`, `err=none`, `tx=14`;
    - `mqtt selftest` → `OK`;
    - porta 1883 sem resposta (timeout); porta 8883 aberta.
  - **28/11, Lumen → placa pelo broker:** com o Lumen 0.7.33 pareado pelo código da placa, o contador `rx` da placa foi de 0 para 30.
    - O código foi entregue pela USB com `!h mqtt pair` direto na área de transferência, sem aparecer na tela; o comando existe só no perfil de teste.
    - O Lumen 0.7.32 fechava ao parear; o problema foi corrigido no Lumen 0.7.33.
  - **28/11, celular:** o Segunda Mente 1.0.21 leu o QR da placa. O console do EMQX (Monitor → Clients) mostrou `lumen-`, `placa-` e `celular-<sala>` conectados com o usuário `mochi`.
  - **Teste de tarefa:** o dono criou uma tarefa no celular e ela apareceu na placa e no Lumen. O tempo foi observado pelo dono, não cronometrado.
- **Tráfego medido em 28/11 (risco da cota de 1 GB por mês):**
  - o snapshot de agentes tem 934 B em claro, cerca de 1,4 KB cifrado;
  - enquanto há agentes trabalhando, o `seq` sobe cerca de 1,5 vez por segundo, e a placa recebeu 44 mensagens por minuto;
  - estimativa: cerca de 11 MB por hora no broker (entrada do Lumen mais entrega à placa e ao celular), ou seja, cerca de 3 GB por mês com o Lumen aberto 10 h por dia;
  - se a cota acabar, o broker é suspenso, sem cobrança (teto US$ 0);
  - ajuste pendente no Lumen: publicar só quando o conteúdo mudar, sem contar a idade, e com um intervalo mínimo maior.
- [x] **Q0.5** Guardar host, porta e credenciais só no gerenciador de senhas e no `sdkconfig` local (fora do git). *(28/11: gerenciador de senhas do dono + NVS da placa; nada no git, no log nem no chat)*

## Aceite (CPQ0)
- Uma mensagem publicada com a credencial `lumen` chega a um assinante com a credencial `celular` em menos de 2 s. *(28/11: credencial única `mochi`; tarefa criada no celular apareceu na placa e no Lumen, tempo observado pelo dono)*
- Conexão sem TLS (porta 1883) recusada ou desativada. *(28/11: 1883 sem resposta)*
- Nenhuma credencial em arquivo versionado. *(28/11: senha só no gerenciador do dono, na NVS da placa e nos cofres do Lumen e do celular)*
