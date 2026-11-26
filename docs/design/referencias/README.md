# Referências do assistente de voz

[Prancha com as 18 telas](00-prancha.png)

Os PNGs individuais têm **480 × 480 px** em formato **quadrado** (D18), com fundo preto puro `#000000` de ponta a ponta (sem máscara circular) e margem confortável de **24–28 px** nas bordas. O personagem animado **Mochi** atua como rosto do assistente nas telas principais (D30), acompanhado por Sprout, Peach e Nimbus na seleção de personagem.

A tabela usa **Inter** (Regular 400, Medium 500 e SemiBold 600) e informa o tamanho em pixels e a cor. A paleta **Segunda Mente** usa fundo `#000000`, marfim `#F3EEE6`, cinza quente `#AAA6A0`, âmbar `#E99A3D` (apenas em ação principal ou estado ativo) e divisores `#33312E`, sem azul nem gradientes.

| Arquivo | Tela | Fase e decisão | Conteúdo | Inter (px · peso · cor) | Traços e indicadores |
|---|---|---|---|---|---|
| [`01-descanso.png`](01-descanso.png) | Descanso | V1 · D11 · D18 · D30 | Barra topo (Wi-Fi, SD, bateria `78%`), Mochi dormindo à esquerda, `14:32` e `qui, 26 de nov` à direita, divisor e rodapé acionável. | 82 · 600 · marfim / 24 · 400 · cinza quente / 22 · 600 · âmbar / 22 · 500 · marfim / 18–19 · 500 · cinza quente | Mochi dormindo, Wi-Fi, SD, bateria, divisor `#33312E` |
| [`02-ouvindo.png`](02-ouvindo.png) | Ouvindo | V1/V2 · D7 · D30 | Mochi ouvindo com aura âmbar sutil, barras de amplitude da voz, rótulo `Ouvindo` e ação `Toque para terminar`. | 36 · 600 · marfim / 22 · 600 · âmbar | Mochi ouvindo, barras âmbar, divisor `#33312E` |
| [`03-pensando.png`](03-pensando.png) | Pensando | V1/V2 · D30 | Mochi pensando (olhando de lado + pontos), rótulo `Pensando` e transcrição do pedido. | 36 · 600 · marfim / 26 · 400 · cinza quente | Mochi pensando, divisor `#33312E` |
| [`04-falando.png`](04-falando.png) | Falando | V1/V2 · D11 · D30 | Mochi falando no topo, nome `Mochi`, resposta em texto legível e ação `Voltar ao descanso`. | 29 · 500 · marfim / 22 · 600 · âmbar / 22 · 500 · marfim | Mochi falando, ondas âmbar, divisor `#33312E` |
| [`05-tarefa-anotada.png`](05-tarefa-anotada.png) | Tarefa anotada | V3 · D2 | Confirmação `Anotado: Comprar leite` e atalhos `Ver tarefas` / `Fechar`. | 36 · 600 · marfim / 30 · 500 · marfim / 21 · 400 · cinza quente / 22 · 600 · âmbar | Ícone de confirmação âmbar, divisor `#33312E` |
| [`06-tarefas.png`](06-tarefas.png) | Tarefas | V3 · D11 | Três linhas acionáveis com caixas de seleção, divisores finos e rodapé. | 34 · 600 · marfim / 25 · 500 · marfim / 22 · 500 · cinza quente / 19–20 · 400 · cinza quente | Caixas de seleção (âmbar quando marcada), divisores `#33312E` |
| [`06b-tarefas-vazia.png`](06b-tarefas-vazia.png) | Tarefas vazias | V3 · D11 | Estado vazio e exemplo de comando de voz (`anotar comprar café`). | 34 · 600 · marfim / 30 · 600 · marfim / 23 · 400 · cinza quente / 22 · 600 · âmbar | Divisores `#33312E` |
| [`07-lembrete.png`](07-lembrete.png) | Lembrete | V6 | Horário `15:00`, conteúdo `Tomar remédio` e ações divididas `Adiar 10 min` e `Concluir`. | 76 · 600 · marfim / 32 · 600 · marfim / 22 · 600 · âmbar / 22 · 500 · cinza quente / 20 · 500 · âmbar | Sino âmbar, divisores horizontal e vertical `#33312E` |
| [`08-personagem.png`](08-personagem.png) | Personagem | V4/V7 · D9 · D30 | Mochi atual, personalidade, prévia dos 4 personagens (Mochi, Sprout, Peach, Nimbus) e atalho para troca. | 44 · 600 · marfim / 22 · 400 · cinza quente / 22 · 600 · âmbar / 20 · 400 · cinza quente | Avatares dos 4 personagens, seleção âmbar, divisor `#33312E` |
| [`08b-trocar-personagem.png`](08b-trocar-personagem.png) | Trocar personagem | V7 · D9 · D30 | Lista dos quatro personagens do firmware (Mochi `#FFF8F0`, Sprout `#C8EDC2`, Peach `#FCD8B4`, Nimbus `#D6E4FF`) com estado ativo. | 30 · 600 · marfim / 24 · 600 · marfim / 19 · 400 · cinza quente / 19 · 600 · âmbar | Avatares desenhados, divisores `#33312E` |
| [`09-musica.png`](09-musica.png) | Música | V7 | Faixa, artista, barra de progresso âmbar, controles (`80×80` px) e volume. | 32 · 600 · marfim / 23 · 400 · cinza quente / 20 · 500 · âmbar / 18 · 400 · cinza quente | Ícones de transporte, progresso âmbar, divisores `#33312E` |
| [`10-casa.png`](10-casa.png) | Controle de casa | V7 | Confirmação `Luz da sala acesa` e estado textual de três aparelhos. | 31 · 600 · marfim / 24 · 500 · marfim / 21 · 500 · âmbar / 21 · 500 · cinza quente | Divisores `#33312E` |
| [`11-pesquisa.png`](11-pesquisa.png) | Pesquisa na web | V7 | Pergunta consultada, resposta breve e metadado com fonte ilustrativa. | 32 · 600 · marfim / 26 · 400 · marfim / 20 · 400 · cinza quente / 22 · 600 · âmbar | Divisores `#33312E` |
| [`12-erro-wifi.png`](12-erro-wifi.png) | Sem Wi-Fi | V1 · D18 | Estado da rede, `Tentar de novo` e atalho `Configurar Wi-Fi` na tela. | 34 · 600 · marfim / 24 · 400 · cinza quente / 22 · 600 · âmbar / 22 · 500 · marfim | Ícone Wi-Fi desconectado âmbar, divisor `#33312E` |
| [`13-erro-ia.png`](13-erro-ia.png) | Falha da IA | V1 · D5 | Indisponibilidade do serviço e ação `Tentar de novo`. | 31 · 600 · marfim / 24 · 400 · cinza quente / 22 · 600 · âmbar | Ícone de alerta âmbar, divisor `#33312E` |
| [`13b-limite-gasto.png`](13b-limite-gasto.png) | Limite de gasto | V1 · D5 | Estado de bloqueio por limite mensal de gasto. | 34 · 600 · marfim / 24 · 400 · cinza quente / 22 · 600 · âmbar | Ícone de alerta âmbar, divisor `#33312E` |
| [`14-sem-cartao.png`](14-sem-cartao.png) | Cartão SD ausente | V5 | Aviso sobre ausência do cartão e continuidade do assistente. | 34 · 600 · marfim / 24 · 400 · cinza quente / 22 · 600 · âmbar | Ícone SD ausente cinza quente, divisor `#33312E` |
| [`15-bateria-fraca.png`](15-bateria-fraca.png) | Bateria fraca | — | Percentual `12%` em destaque e orientação para carregar via USB-C. | 68 · 600 · marfim / 31 · 600 · âmbar / 24 · 400 · cinza quente / 22 · 500 · marfim | Ícone bateria baixa âmbar, divisor `#33312E` |

## Comportamento previsto no LVGL

- Aproveitar toda a área útil quadrada de **480 × 480 px** respeitando margem de segurança de **24–28 px** nas quatro bordas.
- Usar áreas de toque de pelo menos **80 × 80 px** para ações. Na lista de tarefas e na seleção de personagens, toda a linha é acionável.
- No descanso e na escuta, o personagem **Mochi** reage com expressões dedicadas (dormindo, ouvindo com brilho/barras âmbar moduladas pela voz, pensando e falando com movimento de boca).
- Permitir rolagem dentro da área de conteúdo na lista de tarefas e no texto da resposta falada, mantendo a ação de voltar/interromper acessível.

## Limites

Estas imagens são referências geradas, com textos e dados de exemplo. Os estados representam momentos estáticos dos fluxos. A legibilidade física, o toque, as animações do personagem e a renderização em LVGL 9 precisam de validação contínua na placa.

Direção visual consultada no [DESIGN.md do Segunda Mente](https://github.com/playertwo1/segundamente-app/blob/main/DESIGN.md) e nas [pranchas aprovadas](https://github.com/playertwo1/segundamente-app/tree/main/.impeccable-mobile/references/amoled-v3-ios).
