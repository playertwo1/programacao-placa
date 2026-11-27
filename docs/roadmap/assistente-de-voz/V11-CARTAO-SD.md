# V11 — Cartão SD

**Estado:** Em andamento (V11.2 e V11.4 implementadas e validadas na placa; V11.1/V11.3 aguardando decisão do usuário sobre o que guardar e eventual formatação FAT32 do cartão). **Checkpoint:** CP11. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** o assistente usa o cartão SD para o que o usuário decidir, sem perder o que já estava na flash.

**Pré-requisito:** CP10 aprovado.

## Subfases
- [ ] **V11.1** Decidir para que serve o SD no assistente (memória, tarefas, áudios gravados, outra coisa) (D12); fotos e música ficaram em ideias guardadas (D31).
- [x] **V11.2** Verificar no esquema da Waveshare a ligação do slot SD e montar o cartão no firmware. Evidência: pinos `BSP_SD_CLK=GPIO2`, `BSP_SD_CMD=GPIO1`, `BSP_SD_D0=GPIO3` em `esp32_s3_touch_amoled_2_16.h` e montagem opcional `bsp_sdcard_mount()` em `firmware/main/main.c` (`format_if_mount_failed=false`; cartão físico detectado pelo barramento, aguardando decisão para formatar FAT32 caso esteja em exFAT).
- [ ] **V11.3** Mover ou copiar os dados decididos em V11.1 para o SD, com retorno à flash se o cartão faltar.
- [x] **V11.4** Mostrar na tela de descanso se o cartão está presente. Evidência: indicador discreto `SD` / `Sem SD` na barra superior de `firmware/main/main.c` (`s_sd_lbl`), validado via `!snap` na tela real.

## Aceite (CP11)
- Com o cartão: os dados decididos ficam no SD e sobrevivem ao reinício.
- Sem o cartão: o assistente continua funcionando e avisa na tela.
