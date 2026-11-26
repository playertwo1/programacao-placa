# V0 — Conexão com a IA

**Estado:** Não iniciada. **Checkpoint:** CP0. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** o serviço de voz está escolhido, e a placa abre uma conexão segura com ele, manda uma frase gravada e toca a resposta em voz.

**Pré-requisito:** nenhum.

## Subfases
- [ ] **V0.1** Decidir o serviço de voz único (D6): conferir nas páginas oficiais preço por minuto, suporte a português do Brasil, chamada de ferramentas (para anotar tarefas) e uso por WebSocket, para OpenAI Realtime e Gemini Live. Registrar no questionário como decisão nova.
- [ ] **V0.2** Criar a chave exclusiva da placa com limite de gasto no painel do serviço (o usuário faz) (D5).
- [ ] **V0.3** Adicionar a chave e o modelo ao menuconfig (`firmware/main/Kconfig.projbuild`), sem valor padrão no git.
- [ ] **V0.4** Abrir conexão TLS/WebSocket a partir da placa e registrar no log o tempo de conexão.
- [ ] **V0.5** Enviar o áudio gravado (a partir de `audio.c`) e tocar a resposta em voz no alto-falante.

## Aceite (CP0)
- Uma frase falada recebe resposta em voz, 3 vezes seguidas, sem reiniciar a placa.
- `git grep` não encontra a chave em nenhum arquivo versionado.
