# V7 — Ponte com o celular

**Estado:** Não iniciada. **Checkpoint:** CP7. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** com o celular perto, a placa conversa com o Segunda Mente por Bluetooth LE: as tarefas vão e voltam entre a placa e o app, as notificações do celular aparecem na placa e a placa pode ser configurada pelo app (D36 a D40).

**Pré-requisito:** CP6 aprovado (reaproveita o pareamento e a sincronização de tarefas da ponte com o Lumen).

## Subfases
- [ ] **V7.1** Ler o Segunda Mente (`playertwo1/segundamente-app`, Flutter): onde moram as tarefas, como sincronizam hoje e que pacote de Bluetooth LE serve (verificar); escolher o formato das mensagens, igual ao da ponte com o Lumen quando possível.
- [ ] **V7.2** Bluetooth LE no firmware junto com o Wi-Fi, medindo a memória interna livre: sem novas falhas de desenho da tela (Risco da revisão).
- [ ] **V7.3** Parear a placa com o Segunda Mente pelo código de 6 dígitos (D26), com chave própria revogável no app.
- [ ] **V7.4** Tarefas nos dois sentidos: anotada na placa aparece no app, criada no app aparece na placa, sem duplicar (identificador único por tarefa) (D37).
- [ ] **V7.5** Notificações do celular na placa: ligações, WhatsApp e avisos, com a permissão de leitura de notificações do Android, filtrando por app (D37).
- [ ] **V7.6** Configurar a placa pelo app: Wi-Fi, cidade, pareamento e personagem (D37).
- [ ] **V7.7** Celular longe ou app fechado: a placa segue sozinha; as tarefas pendentes vão quando o celular voltar.

## Aceite (CP7)
- "Anota comprar leite" na placa aparece no Segunda Mente uma única vez; uma tarefa criada no app aparece na placa.
- Uma mensagem de WhatsApp aparece na placa em até 5 s, 3 vezes seguidas.
- O Wi-Fi da placa é trocado pelo app sem recompilar.
- Nenhuma falha ESP_ERR_NO_MEM no log com Bluetooth e Wi-Fi ligados durante uma pergunta à IA.
