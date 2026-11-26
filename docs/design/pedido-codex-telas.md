# Pedido ao Codex: imagens de referência das telas do assistente de voz

## Tarefa

Gere imagens de referência de **todas as telas** do assistente de voz da placa Waveshare ESP32-S3-Touch-AMOLED-2.16, seguindo a direção visual do app **Segunda Mente**. São referências para implementar depois em LVGL 9; não escreva código de firmware nem altere `firmware/`.

Antes de gerar, leia:

- Direção visual do Segunda Mente: [DESIGN.md](https://github.com/playertwo1/segundamente-app/blob/main/DESIGN.md)
- Pranchas aprovadas do app (inspiração de ritmo, tipografia e ícones): [.impeccable-mobile/references/amoled-v3-ios/](https://github.com/playertwo1/segundamente-app/tree/main/.impeccable-mobile/references/amoled-v3-ios), sobretudo `03-chat-review.png`, `09-navigation-chat-icons.png`, `10-primary-states.png`, `11-capture-quick-record.png` e `14-companion-profile-states.png`
- Decisões do assistente: [docs/questionario/2026-11-26-assistente-de-voz.md](../questionario/2026-11-26-assistente-de-voz.md)
- Fases: [docs/roadmap/ASSISTENTE-DE-VOZ.md](../roadmap/ASSISTENTE-DE-VOZ.md)

## A tela da placa (restrições físicas)

- **Quadrada**, AMOLED, 480×480 px, cerca de 2,16" (D18). Toda a área útil é visível de ponta a ponta; deixe margem confortável de 24–28 px nas quatro bordas.
- Toque capacitivo; alvos de toque com no mínimo ~80 px (a tela é pequena e fica na mesa).
- Vista de perto, numa mesa: texto principal grande. Hora em torno de 72–88 px; corpo 24–28 px; metadados 18–20 px.
- Uma tela por vez, sem rolagem longa, exceto a lista de tarefas e o texto da resposta.
- O personagem animado (**Mochi**, D30) é o rosto do assistente nas telas principais (descanso, ouvindo, pensando, falando e escolha de personagem).

## Direção visual (do Segunda Mente)

- Fundo preto puro `#000000` (no AMOLED, preto = pixel apagado).
- Texto principal marfim `#F3EEE6`; secundário cinza quente `#AAA6A0`; divisores `#33312E`.
- Âmbar/cobre `#E99A3D` só em ação importante, seleção e estado ativo (por exemplo o anel de "ouvindo"). Nada de azul.
- Fonte **Inter**. Ícones simples de contorno, da mesma família; ícone funcional sempre com rótulo.
- Poucas superfícies: tipografia, espaço e divisores finos. Sem cartões repetidos, sombras, gradientes ou ornamentos.
- Calmo e editorial. Estado nunca depende só de cor: sempre há texto ("Ouvindo", "Pensando").
- Textos em **português do Brasil, com acentos**. Textos e dados das imagens são ilustrativos.

## Telas a gerar

Uma imagem por tela, com o nome do arquivo indicado. Entre parênteses, a fase do roadmap e a decisão.

| Arquivo | Tela | O que mostra |
|---|---|---|
| `01-descanso.png` | Descanso (V1, D11, D18, D30) | Mochi dormindo à esquerda, hora grande e data à direita, bateria (%), Wi-Fi e SD no topo; rodapé "Toque para falar" e "Tarefas (3)" |
| `02-ouvindo.png` | Ouvindo (V1/V2, D7, D30) | Mochi ouvindo com brilho âmbar + barras de voz, rótulo "Ouvindo", ação "Toque para terminar" |
| `03-pensando.png` | Pensando (V1/V2, D30) | Mochi pensando no topo, rótulo "Pensando", o que o usuário disse em texto pequeno |
| `04-falando.png` | Falando com texto da resposta (V1/V2, D11, D30) | Mochi falando no topo, nome do personagem, texto da resposta em 1 a 3 frases, ação "Voltar ao descanso" |
| `05-tarefa-anotada.png` | Confirmação de tarefa (V3, D2) | "Anotado: comprar leite", confirmação clara, atalho para a lista |
| `06-tarefas.png` | Lista de tarefas (V3, D11) | Lista em linhas abertas com divisores finos; marcar como feita por toque; estado vazio na variação `06b-tarefas-vazia.png` |
| `07-lembrete.png` | Lembrete na hora (V6) | Hora e texto do lembrete, ações "Concluir" e "Adiar 10 min" |
| `08-personagem.png` | Personagem (V4/V7, D9, D30) | Nome, expressão e jeito do personagem atual com prévia dos 4 (Mochi, Sprout, Peach, Nimbus); variação `08b-trocar-personagem.png` para escolher entre eles |
| `09-musica.png` | Música tocando (V7) | Título, artista, pausa/avançar, volume; sem capa grande |
| `10-casa.png` | Controle de casa (V7) | Resultado de um comando ("Luz da sala acesa") e alguns aparelhos com estado em texto |
| `11-pesquisa.png` | Resposta de pesquisa na web (V7) | Resposta curta com a fonte citada em metadado |
| `12-erro-wifi.png` | Sem Wi-Fi (V1) | Uma frase explicando e uma ação textual ("Tentar de novo") |
| `13-erro-ia.png` | Falha da IA ou limite de gasto atingido (V1, D5) | Uma frase por caso; variação `13b-limite-gasto.png` |
| `14-sem-cartao.png` | Cartão SD ausente (V5) | Aviso discreto de que o assistente continua sem o cartão |
| `15-bateria-fraca.png` | Bateria fraca | Aviso discreto com a porcentagem |

## Formato da entrega

- PNG de 480×480 px por tela, em formato quadrado com fundo preto puro `#000000` de ponta a ponta (sem máscara circular), mais uma **prancha** `00-prancha.png` (grade 6×3 com todas as 18 telas).
- Salve em `docs/design/referencias/` neste repositório.
- Crie `docs/design/referencias/README.md` com a tabela acima, ligando cada arquivo, e uma seção **Limites**: são referências geradas, não capturas da placa; textos são exemplos; não foram validadas na tela real.
- Para cada tela, anote no README os tamanhos de fonte e as cores usadas, para facilitar a passagem para LVGL.

## Não fazer

- Não copiar marcas, logos ou telas de outros produtos.
- Não usar azul na interface, gradiente, sombra ou fundo que não seja preto puro.
- Não colocar elementos importantes a menos de 24 px das bordas.
- Não alterar `firmware/` nem nenhum arquivo fora de `docs/design/`.
- Não fazer commit; o usuário revisa as imagens antes.
