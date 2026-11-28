# Agentes

Referências para LVGL 9 na AMOLED de 480 × 480 px. Dados fictícios. A lista mostra até três linhas de 80 px por página, ou duas quando há um pedido pendente. O pedido mais antigo com prazo válido ganha uma ação própria no topo. As linhas seguem a ordem **Erro → Trabalhando → Sua vez → Concluído → Sem notícia**. Um job associado a um pedido continua visível na lista para acesso ao detalhe.

| Arquivo | Decisão |
|---|---|
| [a00-prancha.png](a00-prancha.png) | Visão geral dos 16 estados, em ordem numérica. |
| [a01-vazio.png](a01-vazio.png) | Bento tranquilo e confirmação de que o PC está conectado. |
| [a02-um-trabalhando.png](a02-um-trabalhando.png) | Claude editando, com modelo, esforço e idade visíveis. |
| [a03-varios.png](a03-varios.png) | Primeira página de cinco jobs, com dois trabalhando e um em Sua vez. |
| [a04-precisa-de-voce.png](a04-precisa-de-voce.png) | Pergunta com prazo e atalho para o [P2 existente](../../../roadmap/vibepulse/capturas/p2-question.png). |
| [a05-permissao-sem-aprovar.png](a05-permissao-sem-aprovar.png) | A linha indica decisão no PC. O [P2 de permissão](../../../roadmap/vibepulse/capturas/p2-permission.png) usa só **Deixar no PC** sem autorização para aprovar. |
| [a06-privado.png](a06-privado.png) | A linha preserva o prazo e indica privacidade. O [P2 privado](../../../roadmap/vibepulse/capturas/p2-private.png) omite o texto do pedido. |
| [a07-erro.png](a07-erro.png) | Ícone, rótulo e vermelho distinguem o erro na primeira linha. |
| [a08-desconhecido.png](a08-desconhecido.png) | Exemplo de último estado com 3 min de idade. Exige retenção. |
| [a09-cheio.png](a09-cheio.png) | Oito jobs em três páginas de 3, 3 e 2, com **Ver mais 5** na primeira. |
| [a10-detalhe-job.png](a10-detalhe-job.png) | Projeto em destaque, seguido de provedor, modelo, esforço, estado, atividade e idade. |
| [a11-detalhe-com-pedido.png](a11-detalhe-com-pedido.png) | O detalhe oferece **Ver pedido**, com tempo restante. |
| [a12-tudo-concluido.png](a12-tudo-concluido.png) | Bento em um snapshot fresco com dois jobs concluídos. |
| [a13-pc-desligado.png](a13-pc-desligado.png) | Idade e linhas esmaecidas dos últimos dados. O exemplo de 3 min exige retenção. |
| [a14-fora-de-casa.png](a14-fora-de-casa.png) | A mesma lista de a03, recebida pelo broker. |
| [a15-textos-longos.png](a15-textos-longos.png) | Elipse no projeto e na pergunta. Modelo ausente recebe rótulo explícito. |
| [a16-recentes-proposta.png](a16-recentes-proposta.png) | Histórico opcional de conclusões. Exige contrato novo. |
| [a17-navegacao.png](a17-navegacao.png) | Mapa de 1440 × 480 com **Agentes ← Descanso → Uso**, faixa tocável e dica de borda âmbar. |
| [a18-transicao.gif](a18-transicao.gif) | Ciclo de 480 × 480 com entrada a partir da esquerda e volta ao Descanso. |
| [a19-varios-pagina-2.png](a19-varios-pagina-2.png) | Os dois jobs concluídos da segunda página de a03, dentro dos 120 s. |

## Medidas para LVGL

As caixas usam **(x, y, largura, altura)** em pixels, com origem no canto superior esquerdo. As posições de texto são o início visual da linha. Fonte Inter Regular 400 e SemiBold 600. Fundo **#000000**, texto **#F3EEE6**, secundário **#AAA6A0**, divisor **#33312E**, pedido **#21190F** com contorno **#604622**, controle **#1C1B19**, Claude e ações pendentes **#E99A3D**, Codex **#BF9AFF**, erro **#FF827C**. O lilás distingue Codex do âmbar de Claude e do vermelho de erro e unifica a cor proposta para Agentes, Uso e Histórico. O nome do provedor aparece em texto.

| Elemento | Caixa, tipo e toque |
|---|---|
| Cabeçalho das telas Agentes e Detalhe | Título (24, 32, 314, 36), 36 semibold marfim. Resumo (24, 81, 432, 20), 20 cinza. Divisor em y=114. **Voltar** em (330, 24, 126, 80), 24 semibold marfim e chevron à esquerda. Cápsula visível (330, 25, 126, 48). |
| Linha de job na posição y | Toque (24, y, 432, 80) abre Detalhe. Cartão (24, y+2, 432, 74), raio 15, preenchimento #1C1B19 e contorno #33312E de 1 px, como em Uso. Projeto (36, y+10), 24 semibold. Provedor em (36, y+45), atividade ou idade em (118, y+45), ambos 20. Estado em 20 alinhado à direita em (413, y+45), com ícone de 15 px à esquerda. Chevron em (437, y+38). |
| Pedido | Toque (24, 126, 432, 96) abre P2. Rótulo (40, 141, 313, 24), 24 semibold âmbar. Anel (354, 142, 23, 23) e prazo de 24 semibold alinhado à direita em (439, 140). Prévia (40, 181, 374, 20), 20 marfim, com chevron em (437, 190). |
| Rodapé de paginação ou pedido | Toque (24, 376, 432, 80). Paginação com contorno (24, 389, 432, 54) e texto em (240, 404), 24 semibold marfim. Ação de pedido em (240, 407), 24 semibold âmbar. |
| a01 e a12 | Recorte do Bento chibi (132, 143, 216, 144), com olhos fechados em a01 e olhos abertos em a12. a01 centraliza texto em y=316 e 352, 24. a12 usa y=296 em 36 semibold e y=348 em 24 cinza. |
| a02 | Linha y=127. Metadados em (24, 228, 432, 20), 20 cinza. |
| a03, a07, a09 e a14 | Linhas y=122, 202 e 282. a03, a09 e a14 têm paginação no rodapé. |
| a04, a05, a06 e a15 | Pedido em y=126. Primeira linha y=230. a04 tem segunda linha y=310. a15 mostra modelo em (24, 332, 432, 20), 20 cinza. |
| a08 e a13 | Linhas y=126 e, em a13, y=206. Em a13 todos os rótulos usam o cinza secundário. |
| a10 e a11 | Projeto (24, 141, 432, 48), 48 semibold. Provedor (24, 204, 432, 24), 24 âmbar. Modelo e esforço (24, 246, 432, 24), 24 cinza. Estado (56, 291, 400, 24), 24 semibold âmbar e ícone em (25, 293, 19, 19). Atividade e idade (24, 336, 432, 24), 24 marfim. a11 tem ação no rodapé. |
| a16 | Subtítulo (24, 139, 432, 24), 24 semibold, linhas y=182 e 262. |
| a17 e a18 | Descanso usa faixa de toque proposta (120, 0, 240, 80) e rótulo de 20 px centrado em x=240, y=23. Traço (24, 215, 4, 37), cinza #33312E quando neutro e âmbar quando pendente. As setas sobre as junções da prancha e o marcador de dedo do GIF são anotações de demonstração. Descanso reutiliza o [Bento chibi clássico](../inicio-bento-chibi-05-classico-480.png). O estado vazio usa a [pose de olhos fechados](../bento-chibi-poses-preview.png). Uso reutiliza a arte de referência. |
| a19 | Linhas y=122 e 202. Rodapé **Página anterior**. |

Na primeira página de a03 e a14 a ordem é Claude trabalhando, Codex trabalhando e Claude em Sua vez. A segunda tem Claude e Codex concluídos. Na lista cheia, o rodapé avança e oferece **Página anterior** na última página. Na página intermediária, dividir a faixa em dois alvos de 212 × 80 px, separados por 8 px. Preservar o pedido no topo enquanto válido e recalcular a paginação se ele surgir ou expirar.

## Vocabulário

- Estados **Trabalhando**, **Sua vez**, **Precisa de você**, **Concluído**, **Erro** e **Sem notícia**. **Sua vez** indica que o agente aguarda outra instrução. **Precisa de você** indica pergunta ou permissão bloqueante e com prazo.
- Atividades **Lendo**, **Editando**, **Buscando**, **Rodando**, **Testando**, **Compilando**, **Esperando**. Idade com **há 4 s**, **há 3 min**, **há 1 h**. Prazo restante em **m:ss**.
- **Em casa** indica LAN. **Fora de casa** indica broker. **PC desligado** corresponde à presença offline informada pelo Lumen.
- Medir texto na largura do elemento e encerrar com **…** preservando caracteres UTF-8. O exemplo longo usa o nome de pasta, e o pedido privado exibe apenas estado e prazo. Associar o pedido ao detalhe somente quando o provedor e o projeto identificarem um único job. Caso contrário, abrir o pedido pelo topo da lista.

## Navegação e movimento

| Onde | Ação | Destino |
|---|---|---|
| Descanso | Arrastar para a direita, dx ≥ 90 px e abs(dy) ≤ 80 px | Agentes entra pela esquerda. |
| Descanso | Tocar na faixa de agentes | Agentes, com a mesma direção de entrada. |
| Descanso | Arrastar para a esquerda, dx ≤ −90 px e abs(dy) ≤ 80 px | Uso. |
| Descanso | Arrastar para baixo, dy ≥ 90 px e abs(dx) ≤ 80 px | Ajustes. |
| Descanso | Segurar o rosto | Conversa. |
| Agentes | Arrastar para a esquerda, dx ≤ −90 px e abs(dy) ≤ 80 px, ou tocar **Voltar** | Descanso entra pela direita. |
| Agentes | Tocar nos controles de página | Próxima página ou página anterior. |
| Detalhe | Tocar **Voltar** | Agentes na página de origem. |
| P2 em tela cheia | Fechar, concluir ou expirar | Restaurar a tela de origem. De Agentes, preservar página e detalhe se o job ainda existir. De Descanso, retornar ao Descanso. |

Uma sequência de toque produz só um resultado. Ao confirmar gesto ou pressão longa, cancelar o toque na faixa ou linha. As zonas de confirmação horizontal e vertical são disjuntas. Ao abrir o P2, guardar a origem para restaurá-la mesmo se o pedido mudar durante a sobreposição.

O GIF segue o dedo por **120 ms** até **96 px**. A tela percorre os **384 px** restantes em **240 ms**, usando desaceleração cúbica **1 − (1 − t)³**. A volta usa a mesma curva e o sentido oposto. O marcador de dedo identifica a direção apenas no GIF. Com movimento reduzido, trocar instantaneamente quando o gesto for aceito. No uso normal, o ícone de **Trabalhando** é estático. O anel do pedido pode reduzir em passos de 1 s, sincronizado com o prazo numérico.

## Exige contrato novo

- **a08 e a13** mostram dados antigos além da janela atual de 120 s. Para esses exemplos, conservar na placa uma cópia do último snapshot por até **5 min** com instante de recepção e idade original do job. O estado fica **Sem notícia** e sai da contagem de ativos. Isso exige mudança na retenção local. Caso o estado precise sobreviver a reinícios, publicar o instante de observação na origem.
- **a16** propõe manter conclusões por **30 min**, com até oito registros no Lumen. O produtor precisa informar **completed_at** em segundos Unix por job e fornecer uma coleção de concluídos com identidade estável (**task_id**, provedor e projeto). A idade da última notícia continua usando **updated_ms**. a12 e a19 usam apenas conclusões ainda dentro da janela atual.

## Tipografia

A família adotada é Inter. A escala usa 36 px para o título Agentes, 24 px para projetos, ações e o prazo em destaque e 20 px para estados, metadados e a prévia da pergunta. O detalhe preserva o tamanho de 48 px para o nome do projeto.

## Limites

PNGs e GIF são referências compostas com dados ilustrativos. Descanso e Uso reutilizam imagens de referência do projeto. Legibilidade física, toque, animação e restauração do P2 ainda precisam de validação em LVGL 9 e na placa.

Decisões para revisão do dono: adoção do lilás para Codex também em Uso e Histórico, retenção de estados sem notícia por cinco minutos e inclusão de Recentes por 30 minutos.
