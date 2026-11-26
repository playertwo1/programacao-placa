# V11 — Cartão SD

**Estado:** Não iniciada. **Checkpoint:** CP11. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** o assistente usa o cartão SD para o que o usuário decidir, sem perder o que já estava na flash.

**Pré-requisito:** CP10 aprovado.

## Subfases
- [ ] **V11.1** Decidir para que serve o SD no assistente (memória, tarefas, áudios gravados, outra coisa) (D12); fotos e música ficaram em ideias guardadas (D31).
- [ ] **V11.2** Verificar no esquema da Waveshare a ligação do slot SD e montar o cartão no firmware.
- [ ] **V11.3** Mover ou copiar os dados decididos em V11.1 para o SD, com retorno à flash se o cartão faltar.
- [ ] **V11.4** Mostrar na tela de descanso se o cartão está presente.

## Aceite (CP11)
- Com o cartão: os dados decididos ficam no SD e sobrevivem ao reinício.
- Sem o cartão: o assistente continua funcionando e avisa na tela.
