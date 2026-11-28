# Histórico de atividades dos agentes por 24 horas

**Estado:** recorte MQTT implementado na placa e no Lumen, com testes sintéticos. Aceite de produção pendente de instalar o Lumen compatível.

**Pedido:** na tela **Agentes** da Waveshare ESP32-S3 AMOLED 2,16", consultar o que os agentes fizeram depois que deixam de aparecer como ativos.

## Recorte implementado na PR

[PR do produtor no Lumen](https://github.com/playertwo1/lumen/pull/4).

A placa recebe um snapshot separado, cifrado e limitado a 64 turnos. Valida o envelope e o esquema, grava o cache quando o conjunto muda e expira a apresentação pela hora original de fim. A lista mostra provedor, horário e resultado, com cobertura parcial e última atualização. O produtor do Lumen reconstrói eventos explícitos dos logs locais persistentes, com até 32 arquivos recentes por provedor e 256 KiB por arquivo. Assim, sessões com mais dados podem gerar histórico parcial. LAN, detalhamento por categoria/duração e cobertura de Antigravity ficam para uma extensão após validar as fontes. O aceite em tráfego real é separado dos testes sintéticos.

## Bancada de 28/11/2026

- Lumen: compilação da biblioteca Rust e três testes passaram. O teste com broker local confirmou retenção e entrega cifrada a um assinante que chegou depois.
- Placa: build ESP-IDF 6.1.1 da revisão `0a273f0`, `app-flash` na COM7, somente partição de aplicativo em `0x10000`, com hash confirmado pelo esptool. Foram conferidas 27 tarefas e 12 memórias antes e depois.
- Harness na placa: autoteste de janela, parser e envelope; Histórico com três registros sintéticos de Claude/Codex; volta por gesto; Descanso econômico Central após 30 s e Matriz de pontos após 10 s, com despertar por toque simulado. A seleção voltou a Central/30 s após os testes.
- Pendências: instalar um Lumen que inclua a PR do produtor e conferir um turno real chegando pelo broker configurado, inclusive com a placa offline. Botão lateral e consumo ainda pedem verificação física.

## O que acontece hoje

O [snapshot v2](../mqtt/PROTOCOLO.md#agentes-e-cotas-etapa-p-ideias-do-vibepulse) descreve atividade atual, não um diário. Em [hub.c](../../../firmware/main/hub.c), `parse_status_agentes` aceita só estados vivos `working`, `waiting` e `error`, descarta itens com mais de 120 s, e `jobs_ativos` soma o tempo desde a recepção. A placa pode receber `done` no formato, mas não o usa para renderizar a lista de ativos. Um item que some também pode ter perdido sinal, expirado ou saído do conjunto limitado da lista. O [P4](P4-HISTORICO.md) já tem mapa de calor de cota, que não lista atividades por turno.

**Não aumentar o tempo de vida de Agora de dois minutos para 24 horas.** Isso misturaria concluído com ativo, poluiria o indicador na tela de descanso e ainda perderia atividades que a placa não viu.

O Descanso econômico desta PR usa somente a contagem dos jobs trabalhando no snapshot atual. A escolha do relógio, o tempo de inatividade e o despertar são locais à placa. O histórico de 24 h depende dos eventos terminais do Lumen descritos abaixo e tem aceite separado.

## Experiência na placa

Na própria tela **Agentes**, manter **Agora** como visão inicial e acrescentar **Histórico · últimas 24 h**, com toque e retorno claros. Histórico é uma janela móvel a partir do fim da atividade, não “desde meia-noite”. Ordenar do fim mais recente ao mais antigo, manter o item disponível durante todo o período e não exigir que a placa estivesse online no momento da conclusão quando a fonte a registrou.

- Uma linha por rodada/tarefa observada, com provedor, hora local, desfecho e frase curta montada a partir de dados permitidos (ex.: “Codex · 16:42 · Revisão concluída” se houver categoria comprovada, ou “Codex · 16:42 · Turno concluído”). Em detalhe, mostrar duração se início/fim forem confiáveis e projeto curto ou apelido permitido se configurado. Não descrever mudanças específicas que não foram recebidas. “O que foi feito” aqui é histórico de rodadas com contexto resumido, não transcrição ou log de ferramentas.
- Rótulos distintos para **Concluído**, **Interrompido**, **Falhou** quando houver evento terminal explícito; espera por atenção fica em Agora enquanto pendente. Encerramento de sessão depois de fim de turno não cria outra linha. Nova rodada na mesma sessão gera outro registro. Desconexão, silêncio, timeout, sobreposição de snapshot, suspensão ou saída do Lumen não produzem conclusão.
- Sem registros com sincronização confirmada: “Nenhuma atividade nas últimas 24 h”. Lumen antigo/sem suporte: “Histórico indisponível neste Lumen”. Sem conexão: usar último histórico válido, mostrar “Última atualização …”; sem cache, dizer que aguarda conexão. Se houver limite ou falha parcial, indicar “Histórico parcial” e mostrar a cobertura conhecida, sem inventar lacunas. Não emitir alerta de atenção nem som ao abrir/recarregar histórico.

## Proposta técnica em duas partes

### 1 Fonte e retenção no Windows

Coordenação necessária com o Lumen: a placa sozinha não consegue reconstruir histórico confiável. No Lumen, registrar transições terminais confirmadas a partir do fluxo local de agentes, antes de reduzir para o snapshot de Agora. Acompanhar o [Lumen #2](https://github.com/playertwo1/lumen/pull/2) para a semântica do Antigravity; não impedir o início com Claude/Codex se os sinais terminais deles estiverem verificados. No Antigravity, uma chamada ao modelo ou `PostInvocation` não prova fim de turno; só habilitar fontes e estados com eventos comprovados. Não ler/exportar conversas inteiras nem instalar coletor.

- A fonte autoritativa é o Lumen local. Persistir eventos resumidos por pelo menos 24 h de janela útil, inclusive após reiniciar o Lumen. Não depender do tópico de presença ou do cache vivo. Para o MVP, sem preenchimento retroativo de conversas anteriores à funcionalidade.
- Usar chave opaca estável por produtor/provedor e rodada, separada de identificadores brutos de sessão; repetição/ordem invertida não duplica nem reabre turno. Um segundo turno da mesma sessão não pode sobrescrever a entrada anterior. Se início e fim existirem em bases diferentes, não chutar duração.
- Esquema inicial a combinar antes de implementar: versão, ID opaco, provedor, desfecho terminal, fim UTC com unidade explícita, duração opcional, categoria permitida e apelido curto opcional. Sem prompts, respostas, comandos, transcrições, caminhos, conteúdo de arquivo, credenciais ou dados de cliente; criar frases fixas na UI. A opção de apelido deve ser conservadora, não copiar caminho ou texto arbitrário do agente.

### 2 Transporte, cache e interface na ESP32

- Preservar `pc/agentes/status`, sua idade e os limites da [release Windows 0.7.34](https://github.com/playertwo1/lumen/releases/tag/windows-v0.7.34). Separar histórico versionado e com tamanho limitado, reaproveitando criptografia e pareamento do MQTT existente. Preferir publicação em lote quando há novos itens e recuperação do intervalo ao reconectar, não heartbeat do histórico. LAN, se suportada no mesmo recorte, deve ler o mesmo registro/IDs e não duplicar linhas. Não ampliar permissões MQTT para canais não necessários.
- Dimensionar a capacidade para a carga real de 24 h. Prototipar limites de quantidade, bytes e RAM considerando mensagem cifrada e buffers em `mqtt_link.c`. Se uma janela não couber em um pacote, usar páginas/lotes limitados e versionados: receber fora de ordem ou só parte não pode substituir silenciosamente um cache íntegro. Não prometer 24 h completas se um teto truncar dados; medir carga e sinalizar parcialidade. Validar esquema, tamanho, timestamp e strings antes de aceitar ou persistir. Não renovar idade pela hora de recepção. Revisão da fonte deve tolerar reinício sem aceitar revisões velhas de pareamento anterior.
- Cache local versionado, limitado e gravado atomicamente pela infraestrutura do projeto, fora da tarefa LVGL e sem escrita em flash por heartbeat. Preservar o último cache válido em falha de carga/transferência; limpar em revogação, troca de sala/pareamento e reset aplicável, sem mexer em tarefas e memórias. Usar horário confiável para o corte UTC; sem sincronização de relógio após reinício, não inventar horário nem concluir que registros ainda têm 24 h de validade. Quando a hora retornar, calcular pela data original do fim, não pela data de download. Colocar o estado de leitura do relógio/cobertura na UX.
- Construir a lista somente quando abrir, rolar/paginar ou chegar uma revisão nova; preservar gesto de retorno, voz, tela de descanso e a lista Agora. Reusar padrões LVGL do firmware, com linhas curtas e priorizar legibilidade no painel de 480×480.

## Ordem de trabalho e aceite

1. **Contrato:** reproduzir o comportamento atual e alinhar versão/limite, ponto de captura e pares firmware/Lumen compatíveis. Definir fixtures sintéticas de duplo turno, fim explícito, cancelamento, erro e ausência de sinal. Não chamar de feito o que está só no simulador.
2. **Firmware com fixtures:** Agora nunca mostra concluídos; histórico mostra duas rodadas do mesmo agente no mesmo dia, mais uma de outro provedor. Confirmar ordenação, fuso, virada da meia-noite, relógio indisponível, item a 23h59 e item fora da janela depois de 24 h. Reabrir a placa sem PC para ver cache anterior, sem misturar outra sala; simular atraso, payload inválido, retenção parcial, duplicação MQTT, caminho LAN/MQTT e alteração de relógio.
3. **Ponta a ponta:** com Lumen compatível, iniciar/terminar uma rodada fictícia com a placa offline, reiniciar o Lumen e fazer a placa recuperar a atividade ao voltar. Depois derrubar o PC no meio de outra rodada: expira em Agora sem gravar “Concluído”. Testar falha/interrupção explícitas e fim de sessão posterior sem linha duplicada. No [P1](P1-AGENTES-AGORA.md), preservar os 120 s e as contagens. No P4, confirmar que o mapa de calor permanece intacto.
4. **Bancada:** rodar build, harness e testes existentes; validar toque/rolagem na unidade física, duas versões cruzadas (firmware novo com Lumen antigo, firmware antigo com Lumen novo), volume MQTT comparado com a referência, tempo para abrir, RAM interna/PSRAM e frequência de gravação. Registrar captura de Agora + Histórico e evidência com dados sintéticos e versões. Sem flash/publicação automática; teste físico fica pendente até executar.

Fora do escopo: histórico de conversas, timeline de cada comando, notificações novas, aprovação remota, integração com o Agent Habitat, alteração de hardware e contas Google. Não limpar presença ao abrir a tela nem manter tarefas concluídas no painel de ativos. Rollback: desabilitar a visão e o fluxo de histórico sem mudar Agora, pareamento, voz ou o mapa de calor.
