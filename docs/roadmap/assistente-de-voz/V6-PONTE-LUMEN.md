# V6 — Ponte com o Lumen

**Estado:** Não iniciada. **Checkpoint:** CP6. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** com o Lumen acessível (mesma rede ou pelo relay), a placa usa a ponte: o Lumen gera a voz e a resposta toca no alto-falante da placa, e as tarefas chegam ao Lumen (e dele ao celular). Sem o Lumen, tudo continua funcionando sozinho (D15, D16, D17, D25, D27).

**Pré-requisito:** CP5 aprovado.

## Subfases
- [ ] **V6.1** Ler no Lumen (`playertwo1/lumen`) o servidor `windows/src-tauri/src/phone_link/server.rs`, o assistente de voz (`voice/mod.rs`) e a transcrição local (`speech/mod.rs`); ler a ponte do esp32-pager (`bridge/`) como referência; decidir se a placa entra como cliente desse servidor ou se precisa de um ponto novo e pequeno.
- [ ] **V6.2** Parear a placa com o Lumen por código de 6 dígitos mostrado na placa e digitado no Lumen (D26); cada lado guarda uma chave própria, revogável no Lumen.
- [ ] **V6.3** Encontrar o Lumen na rede local; se não achar, usar a caixa de mensagens criptografada no relay da V1 (D27); mostrar na tela de descanso qual caminho está ativo.
- [ ] **V6.4** Com o Lumen acessível, mandar o áudio gravado ao Lumen para transcrever no PC e responder; o Lumen gera a voz e devolve o áudio para a placa tocar (D25).
- [ ] **V6.5** Tarefas anotadas na placa são enviadas ao Lumen sem duplicar (identificador único por tarefa), e o que veio enquanto estava longe vai quando voltar.
- [ ] **V6.6** Lumen fechado ou PC desligado no meio de uma conversa: a placa volta ao modo sozinha sem travar.

## Aceite (CP6)
- Mesma rede: "anota comprar leite" é respondido em voz pelo alto-falante da placa e a tarefa aparece no Lumen uma única vez.
- Redes diferentes (PC no roteador do celular): a ponte funciona pelo relay, ou o limite medido fica registrado aqui.
- Com o Lumen fechado: a mesma frase funciona só com texto e bipe na placa.
- Nenhum token do ChatGPT ou do celular trafega para o Lumen nem aparece em log.
