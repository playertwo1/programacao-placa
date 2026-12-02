# Bento: dois firmwares na mesma placa

**Plano v0.1 · 01/12/2026 · decisão de Rafael:** firmware Trabalho/Orbit e firmware Programação/Agent Habitat de verdade, selecionáveis em **Configurações**, com reinício permitido. O objetivo é trocar todos os dias sem cabo, sem regravar a flash a cada troca e sem perder tarefas ou alarmes.

## O que cada firmware faz

| | Trabalho / Orbit | Programação / Agent Habitat |
|---|---|---|
| Tela inicial | Próximo retorno, quantidade pendente, próxima tarefa e alarme | Casa Viva, agentes ativos, pedidos de atenção e uma prévia da cota restante |
| Telas reaproveitadas | Tarefas e Alarmes | Agentes, Uso, histórico de agentes e atalhos para Tarefas e Alarmes |
| Fonte | Orbit em leitura; Segunda Mente pelo caminho de tarefas já usado; alarmes locais | Lumen para estados e cotas. Habitat fornece a referência de cena e personagens, sem portar Godot |
| Não entra | Voz com Orbit, mensagens de WhatsApp, nomes/contas de clientes, envio ou alteração automática de CRM | Coleta duplicada, inventar métricas não disponíveis ou mostrar informação antiga como atual |

Ocupação da cota e gasto são coisas diferentes: mostre usado, restante e renovação por conta e janela quando houver dados. Custo ou tokens só quando a fonte medir. Dados indisponíveis não viram zero. Os dois firmwares compartilham drivers, componentes de UI, relógio, alarme e código de armazenamento, mas geram dois arquivos .bin e inicializam separadamente. Começar no mesmo repositório com dois alvos e um núcleo comum; não criar dois forks.

## Troca em Configurações

1. Mostrar o firmware em uso e disponibilizar **Trocar para Trabalho** ou **Trocar para Programação** nos dois firmwares.
2. Exibir confirmação dizendo que o Bento vai reiniciar. Se o outro firmware não estiver instalado, estiver corrompido ou tiver formato incompatível, não reiniciar. Nunca procurar ou executar um .bin arbitrário no cartão.
3. Não trocar com alarme tocando, gravação em andamento ou alarme iminente. Pausar novas gravações, salvar estado local e fechar gravações de arquivos. O alarme deve voltar a funcionar no novo firmware mesmo sem rede; definir e testar a regra de alarme vencido durante o reinício sem duplicar toque.
4. Selecionar o outro slot com a API de boot do ESP-IDF e reiniciar. No primeiro boot após a seleção, confirmar a imagem só após tela, armazenamento e agendador local passarem no autoteste. Wi-Fi, Lumen, Orbit e microSD ausentes não devem causar rollback. Se falhar antes da confirmação, voltar à última imagem boa.
5. Troca manual no MVP. Agendamento Trabalho/Programação fica para a etapa seguinte, com opção de adiar se houver atividade ou alarme. Não alternar sozinho se o relógio não estiver confiável.

## Como os dois cabem

A placa tem 16 MiB de flash. O [Bento atual](https://github.com/playertwo1/esp32-s3-amoled-2-16/blob/main/firmware/partitions.csv) reserva 8 MiB para um app único, 7 MiB para dados FAT e 512 KiB para coredump. Dois binários locais de novembro mediram cerca de 1,85 MiB cada. Isso dá margem inicial, **mas não confirma o tamanho das duas versões novas nem da imagem de laboratório em uso**.

Candidato de desenho: dividir a área do app em dois slots de 4 MiB; adicionar uma partição de controle de boot no espaço livre após o coredump; preservar offsets e tamanhos de NVS, FAT e coredump. Validar o mapa gerado pelo ESP-IDF, áreas apagadas, alinhamento e tamanho real dos dois binários com margem antes de qualquer flash. Com os dois slots ocupados por produtos distintos, **não usar atualização automática padrão que sobrescreva o “outro slot”**. Primeira instalação e atualizações via USB, por procedimento explícito por slot, preservando o outro firmware. Manter o firmware atual, o mapa antigo e o caminho de restauração acessíveis.

- **Flash interna:** os dois firmwares e a seleção da próxima inicialização.
- **microSD:** arte, temas e backups opcionais. Cada firmware tem tela básica embutida e funciona sem cartão.
- **Dados locais:** tarefas/alarme com formato e versão compartilhados; caches de Orbit e Lumen em espaços distintos, sem migrações automáticas incompatíveis. Dois firmwares não são, por si só, uma barreira de segurança. Não carregar dados bancários reais no piloto.
- **Migração:** backup privado completo (NVS, FAT, bootloader e tabela), hash, teste de restauração em bancada ou placa reserva se houver. Se a migração falhar, restaurar o layout e a imagem originais pelo USB. Não apagar flash nem alterar bootloader ou partições na placa em uso sem autorização específica. Não mexer em eFuses.

## Rede e evidências de 01/12

Manter o notebook no Wi-Fi de 5 GHz e o Bento no de 2,4 GHz, ambos na mesma LAN confiável, sem isolamento entre clientes. Reusar o caminho LAN do Lumen onde já funcionar. Para Orbit, começar com um resumo autorizado, só leitura, com origem, horário de atualização e quantidade de retornos; sem prontuário, WhatsApp, IDs de clientes ou credenciais no payload. Limitar serviço à rede privada, autenticar a placa e não encaminhar porta no roteador. Tailscale é opcional para celular → notebook fora da rede; não é requisito na placa.

- O notebook respondeu nas portas locais usadas pela ponte do Lumen, inclusive no IP do Wi-Fi. Isso confirma que há serviço escutando no notebook, não que o Bento o alcançou.
- O relatório do laboratório Dot já registra uma conversa passando entre placa e Windows pela LAN. É outro serviço; não conta como teste do Lumen.
- Para checar diretamente Lumen, a COM7 não abriu: Windows retornou “Acesso negado”. Nenhum processo foi interrompido. **Falta confirmar na placa** em Uso que aparece **Lumen LAN**, e não MQTT ou Relay. Se não aparecer, conferir endereço configurado, rede de convidados/isolamento e regras existentes antes de propor mudanças.
- Se o notebook dormir, alarmes e funções locais continuam. Dados do PC mostram “Desatualizado” com hora da última atualização ou “Indisponível” se ainda não chegaram.
- O túnel e o firmware de laboratório do Dot ficam fora desta mudança. O checkout local do Bento já contém alterações; não sobrescrever ou misturar com o protótipo.

## Ordem de implementação e aceite

1. **Provar o caminho local:** confirmar “Lumen LAN” na placa real, recuperar após reconexão, identificar o que o Orbit consegue fornecer sem dados de clientes. Usar dados fictícios.
2. **Provar o dual boot com o mínimo:** gerar dois builds identificáveis e validar partições e capacidade sem gravar a placa em uso. Preparar backup e procedimento reversível, obter autorização específica e testar troca com a placa em bancada. Fazer cinco ciclos A → B → A por Configurações, sem computador auxiliar, tanto com rede quanto offline.
3. **Provar recuperação:** rejeitar slot inválido antes do reboot; simular falha controlada no boot de teste e observar volta para a imagem anterior; confirmar recuperação USB. Testar com microSD removido, notebook suspenso, energia cortada em teste controlado e alarme perto da troca. Comparar tarefas, alarmes e configurações antes e depois.
4. **Colocar as telas:** primeiro Orbit com fixture e Casa Viva com estado sintético; depois ligar os dados reais autorizados e validar as telas de Agentes e Uso sem regressão. Usar os mockups de 480 × 480 da conversa como referência, não como captura de firmware pronto.

**Primeira entrega:** dois binários de teste, seletor funcional simulado ou em placa autorizada, mapa verificado, registro de tamanhos e testes, e passos de recuperação. Nada disso é considerado implementado só por constar no plano.

Referências: [ESP-IDF: seleção e rollback](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-reference/system/ota.html) · [ESP-IDF: tabela de partições](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-guides/partition-tables.html) · [Agent Habitat](https://github.com/playertwo1/agent-habitat) · [Orbit PJ](https://github.com/playertwo1/orbit-pj).