# Implementar a navegação v2 da placa em LVGL 9

Implemente no firmware da Waveshare ESP32-S3-Touch-AMOLED-2.16 a interface v2 aprovada pelo dono. O repositório local é `C:/Users/notefael/projetos/esp32-s3-amoled-2-16`.

Primeiro, leia o AGENTS.md aplicável e confira o estado do Git. Preserve mudanças já presentes. Leia [o índice v2](README.md), [as coordenadas](geometria.md), [o mapa](nav/n01-mapa.png), [a prancha](00-prancha.png) e os dois GIFs. Trate a pasta v2 como fonte das decisões visuais e de navegação. Consulte o código que já renderiza as telas, roteia os gestos e sobrepõe P2, e o [contrato atual de MQTT](../../../roadmap/mqtt/PROTOCOLO.md). Reuse LVGL, recursos, dados, ações e mecanismos do firmware atual.

## Navegação

- A placa inicia em **Descanso**. Ordem física da faixa, da esquerda para a direita: **Uso · Agentes · Descanso · Tarefas · Alarmes · Agenda**.
- Arrastar o dedo para a esquerda avança para a direita da faixa. Arrastar para a direita vai para a esquerda. Aceite ≥ 90 px no eixo principal e ≤ 80 px no eixo perpendicular. Nos extremos, mantenha a tela e mostre o feedback breve descrito no README. Um gesto ou uma pressão longa confirmados cancelam o toque da mesma sequência.
- No Descanso, arrastar para baixo abre Configurações, segurar o rosto do Bento por 2 s abre Conversa e tocar na faixa de agentes abre Agentes. O relógio fica sem ação de toque. Alarmes abre pela faixa.
- Em Uso, toque em Claude ou Codex abre o Histórico do provedor. A troca entre provedores é por toque no seletor e arrastar para a direita retorna a Uso. Antigravity fica informativo. Use arrastar para a direita para voltar dos outros detalhes da v2, restaurando a tela e página anteriores. Preserve ações de fechamento próprias, como Cancelar e Fechar.
- O P2 pode sobrepor qualquer tela. Ao fechar, decidir ou expirar, restaure a origem, incluindo provedor, página ou detalhe quando ainda existir. Se um item sumir, volte à lista correspondente. Listas paginam por botões ou vertical, reservando o horizontal à faixa.

## Aparência e interação

- Use as referências de 480 × 480, fundo preto e Inter. Preserve a escala aprovada de 20, 24, 36 e 48 px. Use 80 px no relógio. Respeite as coordenadas, o contraste e os alvos de pelo menos 80 px indicados no guia. Use texto e ícone para os estados. Preserve o lilás do Codex, o âmbar do Claude e o cinza de Antigravity.
- Mostre os seis indicadores nas telas da faixa. No Descanso, faça o Bento chibi chegar até a borda de baixo e use os pontos com contorno escuro sobre o rosto. Exiba notificações na faixa inferior, acima dos pontos. Preserve as referências aprovadas de voz e personagem.
- Em Uso, desenhe as duas cotas de cada provedor com réguas de quadradinhos. Mantenha os estados de previsão, limite, coleta, desconexão e toque.
- Em Agentes, preserve cartões e ordenação. Mostre o pedido pendente com prazo antes dos jobs. Diferencie **Sua vez** de **Precisa de você**. No detalhe mostre apenas os campos disponíveis. Encaminhe **Ver pedido** para P2. No P2, respeite `can_approve`, modo privado, prazo e devolução ao terminal.
- Em Tarefas, separe o alvo da bolinha, que marca como feita, do alvo do cartão, que abre o detalhe. Em Alarmes, a bolinha liga ou desliga e o cartão abre o detalhe. Use confirmação ao apagar tarefas e mantenha as regras existentes de sincronização.
- Use a [Agenda aprovada em linha do tempo](agenda/ag01-agenda.png), com horários numa coluna à esquerda e cartões tocáveis à direita. Tocar abre o evento. Use os dados reais disponíveis e trate dia vazio e horários longos.

## Limites da primeira entrega

Implemente os estados que o firmware e o contrato atual conseguem sustentar. As imagens aprovadas marcadas em **Exige contrato novo** especificam visual, não autorizam ampliar protocolo ou inventar dados. Preserve a validade atual de 120 s dos jobs, a privacidade dos pedidos, a autorização de aprovação e as regras de sincronização. Trate casos indisponíveis com o estado suportado. Deixe históricos novos, cache ampliado, confirmação de origem da decisão, ação em lote e atualização de firmware para trabalho separado. O QR das referências é ilustrativo. No firmware, reaproveite o pareamento real existente.

## Verificação e entrega

1. Revise o diff para isolar a mudança e rode o build e os testes ou harness disponíveis no repositório.
2. Exercite a faixa completa, os dois extremos, Configurações, Conversa, o seletor de Histórico e o retorno por gesto. Verifique também os dois alvos de Tarefas e Alarmes, detalhe da Agenda, notificações e restauração do P2 a partir de mais de uma origem.
3. Se houver placa e autorização para usá-la, capture as seis telas da faixa e exercite o toque real. Registre separadamente o que foi verificado por build, harness, capturas e teste físico. Indique o que ficou pendente.
4. Entregue o resumo dos arquivos e verificações sem commit, push, flash ou publicação até autorização explícita.
