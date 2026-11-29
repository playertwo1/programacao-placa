# Refinamento do Bento

Definição encerrada em 29/11/2026 com as decisões do questionário e o [pacote de referências visuais](../design/referencias/refinamento/README.md). A implementação e o aceite na placa ficam para a próxima etapa.

## Tela

Em Ajustes → Tela, escolher a posição do carregador: embaixo, à direita, em cima ou à esquerda. À direita é o padrão. A rotação deve acompanhar toque, gestos, relógio econômico e telas de aviso. Salvar a preferência.

No Descanso, mostrar apenas o ícone de Wi‑Fi no canto esquerdo. Ao lado da porcentagem da bateria, mostrar os números de agentes em atividade nas respectivas cores: Claude em âmbar, Codex em violeta e Antigravity em verde. O topo dispensa o nome da rede e o texto “agentes ativos”. [Referências visuais](../design/referencias/refinamento/README.md)

## Agentes

Mostrar as últimas 10 sessões encerradas diretamente em Agentes. Com microSD, o Histórico inclui as demais sessões encerradas nas últimas 24 horas. Sem microSD, limitar a retenção a 10. Diferenciar concluído, falhou e cancelado. Ao tocar, mostrar agente, projeto, horário, duração, resultado, um resumo curto do que foi feito e motivo da falha, quando disponíveis. Conversas, comandos e logs completos ficam no PC.

Uma conversa mantém a mesma identidade enquanto o usuário e o agente trocam mensagens, inclusive entre respostas, durante pausas e após reconectar. Ao terminar uma resposta, a sessão pode aparecer como aguardando o usuário em Agentes. Só um sinal explícito e confiável de encerramento da sessão, ou uma ação de encerrar disponível ao usuário, gera uma entrada final no histórico. O fim de uma resposta, uma interrupção recuperável e o tempo sem mensagens não encerram a sessão.

Cada encerramento recebido ao vivo gera uma animação de tela inteira na cor do agente: rosto feliz para concluído, Bento triste se abaixando para falhou e olhos em X para cancelado. Enfileirar por sessão em ordem cronológica, sem repetir a animação em reenvios. Cada animação dura 3 segundos e um toque avança. Interromper a tela atual ou acordar do relógio econômico e retornar ao contexto original quando a fila terminar, salvo se houver aviso aguardando. Se chegar um pedido P2 ou um aviso enquanto a animação está em curso, esperar ela terminar. Encerramentos recebidos após reconectar entram só no histórico.

Aceite: enviar várias mensagens e receber várias respostas na mesma conversa mantém uma sessão em Agentes, sem entrada nem animação de conclusão. Encerrar a sessão gera uma entrada e uma animação. Reenviar o encerramento ou reiniciar o cliente não duplica a entrada.

## Tarefas e avisos

Na lista, a bolinha conclui a tarefa. Tocar no cartão abre detalhes para editar título, descrição, dia, hora e lembrete ou apagar. A seção Concluídas (n) começa recolhida e permite consultar e reabrir. O lembrete toca automaticamente quando a tarefa tem dia e hora e pode ser desligado. Na hora do aviso, oferecer Concluir, Adiar e Dispensar. Dispensar mantém a tarefa pendente.

Em Ajustes, Tarefas, Alarmes e Agenda têm som e volume próprios. Oferecer cinco bipes distintos e prévia imediata ao selecionar. Em Tarefas e Alarmes, permitir ganho até 200%, inclusive acima de 100%. Validar a saída de áudio na placa. Quando avisos vencerem juntos, tocar um de cada vez na ordem alarme, tarefa e evento. Uma animação de agente em andamento termina antes do aviso.

## Alarmes

Alarmes são locais ao Bento. O cartão abre detalhes para editar nome, horário e repetição. Um interruptor na lista liga ou desliga sem abrir detalhes. Permitir uma vez, diário, dias úteis, fins de semana, dias da semana escolhidos, semanal em um dia, e mensal por dia do mês ou posição na semana. Em meses sem o dia escolhido, tocar no último dia do mês.

A duração de Adiar é configurável em Ajustes. O botão central adia até cinco vezes por ocorrência. Ao atingir o limite, o botão silencia o toque atual e preserva ocorrências futuras. Se o Bento estava desligado no horário, mostrar que a ocorrência passou ao religar e preservar a recorrência.

## Agenda

Oferecer Hoje, Próximos 7 dias em linha do tempo e Mês em calendário. Ao tocar num dia, listar eventos, tarefas e lembretes em ordem de horário com ícones por tipo. Permitir consultar datas passadas. Atrasados inclui somente tarefas e lembretes pendentes.

Em Ajustes → Agenda, selecionar calendários visíveis, calendário padrão para criação, visualização inicial, primeiro dia da semana e se tarefas e lembretes aparecem junto dos eventos. O aviso toca na hora por padrão. Cada evento permite configurar antecedência ou desligar o aviso.

Criar, editar e apagar eventos no Bento. Em eventos recorrentes, oferecer só este, este e os próximos ou toda a série. Operações offline ficam na fila. Em conflito com uma alteração externa, mostrar as duas versões no Bento e pedir qual manter.

## Contrato entre os três produtos

- O Google Agenda é a fonte de eventos. Cada produto consulta o Google Agenda para a conta autorizada. O Bento permite criar, editar e apagar eventos, inclusive recorrentes, e sincroniza com o PC desligado. A autorização inicial do Bento começa em Lumen → Ajustes → Placa.
- Uma lista única do Google Tasks é a fonte de identidade, título, descrição, data e conclusão das tarefas. Um serviço compartilhado guarda hora, fuso, lembrete e regra de recorrência, vinculados à identidade da tarefa. A API do Google Tasks descarta a hora e não expõe lembretes ou recorrência. [Referência da API](https://developers.google.com/workspace/tasks/reference/rest/v1/tasks#Task)
- Importar apenas tarefas locais pendentes dos três produtos. Unificar automaticamente apenas cópias da mesma tarefa com vínculo de sincronização comprovado: ID canônico compartilhado ou mapeamento persistente e confiável entre os IDs de origem e destino, no escopo da mesma conta e lista. Título, descrição e dia iguais servem só para sugerir revisão, nunca para decidir que dois registros são a mesma tarefa.
- Sem vínculo comprovado, manter as tarefas separadas. Se registros vinculados divergem em horário, fuso, lembrete, recorrência, ocorrência da série ou versão, preservar as duas versões e encaminhar para revisão no Segunda Mente ou no Lumen; não sobrescrever o agendamento em silêncio. Manter horário, fuso, lembrete e recorrência associados à identidade correta no serviço compartilhado, sem inferi-los da data do Google Tasks.
- Persistir o mapeamento por origem para que uma segunda execução ou retomada após interrupção reutilize os mesmos vínculos. Preservar os dados de origem e os lembretes existentes até verificar o resultado. Não remover automaticamente registros ambíguos.
- Os três produtos permitem criar, editar, concluir e apagar tarefas offline. Reenvios precisam ser idempotentes. Em conflito de versões, pedir revisão mesmo quando os campos alterados forem diferentes. A resolução ocorre no Segunda Mente ou no Lumen e é propagada aos três. O Bento mantém a última versão sincronizada e exibe “Revisar no Segunda Mente ou Lumen”.
- Cada ocorrência recorrente é concluída separadamente. Uma ocorrência atrasada fica em Atrasados enquanto a próxima é criada normalmente. Editar ou apagar oferece esta ocorrência, esta e as próximas ou toda a série, preservando o histórico de ocorrências concluídas.
- Aceite da migração com dados fictícios: duas cópias vinculadas do mesmo retorno, sem divergências, resultam em uma tarefa e um lembrete. Duas tarefas “Conferir lote” com mesma descrição e dia, uma às 09h com 20 min de antecedência e outra às 17h com 10 min, resultam em duas tarefas e dois lembretes (08h40 e 16h50 no fuso da tarefa). Executar duas vezes e retomar após uma interrupção: não criar uma terceira tarefa, não duplicar os alertas nem perder os horários. Cobrir também uma cópia comprovadamente vinculada cujo lembrete diverge: encaminhar para revisão sem perder nenhuma versão.
- Validar com os três produtos: migração repetida, edição offline, conflito e resolução, recorrência e exclusão. Validar também Bento sincronizando com o PC desligado. Definir na implementação como versionar alterações, proteger credenciais e impedir a criação duplicada de ocorrências.
