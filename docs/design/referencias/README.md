# Referências do assistente de voz

[Prancha com as 18 telas](00-prancha.png)

Os PNGs individuais têm 480 × 480 px. O fundo do visor é preto puro `#000000`, com a área externa da máscara em `#181716`. A composição mantém os elementos principais dentro de um raio de 200 px a partir do centro.

A tabela usa Inter e informa o tamanho em pixels e o peso tipográfico. A paleta é marfim `#F3EEE6`, cinza quente `#AAA6A0`, âmbar `#E99A3D` e divisor `#33312E`.

| Arquivo | Tela | Fase e decisão | Conteúdo | Inter (px · peso · cor) | Traços e indicadores |
|---|---|---|---|---|---|
| [`01-descanso.png`](01-descanso.png) | Descanso | V1 · D11 | Hora, data, bateria, Wi-Fi, SD e entrada por toque. | 94 · 650 · marfim / 24 · 400 · marfim / 22 · 600 · âmbar / 19 · 500 · cinza quente | marfim, cinza quente, âmbar |
| [`02-ouvindo.png`](02-ouvindo.png) | Ouvindo | V1/V2 · D7 | Anel de voz, microfone, estado e ação para encerrar a captação. | 36 · 650 · marfim / 22 · 600 · âmbar | âmbar |
| [`03-pensando.png`](03-pensando.png) | Pensando | V1/V2 | Indicador e transcrição do pedido. | 36 · 650 · marfim / 24 · 400 · cinza quente | cinza quente, âmbar |
| [`04-falando.png`](04-falando.png) | Falando | V1/V2 · D11 | Nome do personagem, indicador de fala, resposta e interrupção. | 28 · 500 · marfim / 22 · 600 · âmbar / 19 · 500 · cinza quente | âmbar, divisor |
| [`05-tarefa-anotada.png`](05-tarefa-anotada.png) | Tarefa anotada | V3 · D2 | Confirmação e atalho para a lista. | 36 · 650 · marfim / 22 · 600 · âmbar / 19 · 500 · âmbar | âmbar, divisor |
| [`06-tarefas.png`](06-tarefas.png) | Tarefas | V3 · D11 | Três linhas acionáveis com caixas de seleção e divisores. | 36 · 650 · marfim / 25 · 500 · marfim / 19 · 500 · cinza quente | cinza quente, divisor |
| [`06b-tarefas-vazia.png`](06b-tarefas-vazia.png) | Tarefas vazias | V3 · D11 | Estado vazio e exemplo de comando de voz. | 36 · 650 · marfim / 31 · 650 · marfim / 23 · 400 · cinza quente | cinza quente |
| [`07-lembrete.png`](07-lembrete.png) | Lembrete | V6 | Horário, conteúdo e ações para concluir ou adiar. | 76 · 650 · marfim / 32 · 650 · marfim / 22 · 600 · marfim / 22 · 600 · âmbar / 19 · 500 · cinza quente | divisor |
| [`08-personagem.png`](08-personagem.png) | Personagem | V4/V7 · D9 | Nome, personalidade e entrada para troca. | 59 · 650 · marfim / 24 · 400 · cinza quente / 22 · 600 · âmbar / 19 · 500 · cinza quente | divisor |
| [`08b-trocar-personagem.png`](08b-trocar-personagem.png) | Trocar personagem | V7 · D9 | Três opções com seleção rotulada. | 36 · 650 · marfim / 25 · 650 · marfim / 19 · 400 · cinza quente / 18 · 500 · âmbar | cinza quente, âmbar, divisor |
| [`09-musica.png`](09-musica.png) | Música | V7 | Faixa, artista, pausa, avanço e controle de volume. | 32 · 650 · marfim / 24 · 400 · cinza quente / 22 · 600 · marfim / 22 · 600 · âmbar / 19 · 500 · cinza quente | marfim, âmbar, divisor |
| [`10-casa.png`](10-casa.png) | Controle de casa | V7 | Confirmação do comando e estado textual de dois aparelhos. | 31 · 650 · marfim / 24 · 500 · marfim / 21 · 500 · âmbar / 21 · 500 · cinza quente / 19 · 500 · cinza quente | âmbar, divisor |
| [`11-pesquisa.png`](11-pesquisa.png) | Pesquisa na web | V7 | Resposta breve e metadado com fonte ilustrativa. | 35 · 650 · marfim / 26 · 400 · marfim / 19 · 500 · cinza quente | divisor |
| [`12-erro-wifi.png`](12-erro-wifi.png) | Sem Wi-Fi | V1 | Estado da rede e nova tentativa. | 36 · 650 · marfim / 25 · 400 · cinza quente / 22 · 600 · âmbar | âmbar, divisor |
| [`13-erro-ia.png`](13-erro-ia.png) | Falha da IA | V1 · D5 | Indisponibilidade do serviço e nova tentativa. | 34 · 650 · marfim / 23 · 400 · cinza quente / 22 · 600 · âmbar | âmbar, divisor |
| [`13b-limite-gasto.png`](13b-limite-gasto.png) | Limite de gasto | V1 · D5 | Estado de bloqueio por limite de gasto. | 35 · 650 · marfim / 25 · 400 · cinza quente | âmbar |
| [`14-sem-cartao.png`](14-sem-cartao.png) | Cartão SD ausente | V5 | Aviso sobre o cartão e continuidade do assistente. | 36 · 650 · marfim / 25 · 400 · cinza quente | cinza quente |
| [`15-bateria-fraca.png`](15-bateria-fraca.png) | Bateria fraca | — | Percentual de bateria e orientação para carregar. | 68 · 650 · marfim / 31 · 650 · marfim / 25 · 400 · cinza quente | âmbar |

## Comportamento previsto no LVGL

- Use áreas de toque de pelo menos 80 × 80 px para ações. Na lista de tarefas e na seleção de personagens, toda a linha é acionável. As caixas e os ícones funcionam como indicadores visuais.
- No descanso e na escuta, o visor recebe o toque. Durante a escuta, module o anel âmbar com a amplitude da voz. O indicador de fala e o estado “Pensando” podem ser animados com a mesma geometria dos PNGs.
- Permita rolagem dentro da área de conteúdo na lista de tarefas e no texto da resposta falada. Mantenha a ação “Interromper” acessível durante a fala.

## Limites

Estas imagens são referências geradas, com textos e dados de exemplo. Os estados representam momentos estáticos dos fluxos. A legibilidade física, o toque, as animações e a renderização em LVGL 9 ainda precisam de validação na placa.

Direção visual consultada no [DESIGN.md do Segunda Mente](https://github.com/playertwo1/segundamente-app/blob/main/DESIGN.md) e nas [pranchas aprovadas](https://github.com/playertwo1/segundamente-app/tree/main/.impeccable-mobile/references/amoled-v3-ios).
