# V5 — Cartão SD

**Estado:** Não iniciada. **Checkpoint:** CP5. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** o assistente usa o cartão SD para o que o usuário decidir, sem perder o que já estava na flash.

**Pré-requisito:** CP4 aprovado.

## Subfases
- [ ] **V5.1** Decidir para que serve o SD no assistente (memória, tarefas, áudios gravados, outra coisa) (D12, Em aberto do questionário).
- [ ] **V5.2** Verificar no esquema da Waveshare a ligação do slot SD e montar o cartão no firmware.
- [ ] **V5.3** Mover ou copiar os dados decididos em V5.1 para o SD, com retorno à flash se o cartão faltar.
- [ ] **V5.4** Mostrar na tela de descanso se o cartão está presente.

## Aceite (CP5)
- Com o cartão: os dados decididos ficam no SD e sobrevivem ao reinício.
- Sem o cartão: o assistente continua funcionando e avisa na tela.
