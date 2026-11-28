# Navegação da placa v2

[Mapa de navegação](nav/n01-mapa.png) · [Prancha completa](00-prancha.png) · [Medidas por tela](geometria.md)

A v2 mantém de Agentes os cartões separados, a fonte Inter, a hierarquia de tamanhos e o Bento chibi da versão anterior. As outras famílias usam linhas abertas e separadores. Todos os exemplos são em pt-BR e usam dados fictícios.

As referências desta pasta estão aprovadas visualmente. A seção **Exige contrato novo** delimita os estados sem suporte no contrato atual.

[Prompt de implementação para Claude Code](prompt-claude.md)

## Navegação

- Faixa, da esquerda para a direita: **Uso · Agentes · Descanso · Tarefas · Alarmes · Agenda**. A placa inicia em **Descanso**. Arraste o dedo para a direita para ir à esquerda e para a esquerda para ir à direita. Aceitar ≥ 90 px no eixo principal e ≤ 80 px no eixo perpendicular. Nas pontas, indicar o limite por 150 ms e permanecer na tela.
- No Descanso, arrastar para baixo abre **Configurações**, segurar Bento por 2 s abre **Conversa** e tocar na faixa abre **Agentes**. Alarmes e Agenda são acessados pela faixa. O relógio apenas mostra a hora.
- Em Uso, tocar no cartão de **Claude** ou **Codex** abre o Histórico. O Antigravity é só leitura. Em Histórico, selecione Claude/Codex pelo topo. A volta é por gesto para a direita.
- Nas demais telas de detalhe e nos painéis fora da faixa, arraste para a direita para restaurar a origem. Subfluxos com **Cancelar**, **Fechar** ou outra ação própria também podem ser encerrados por esse controle. As referências de voz aprovadas são reutilizadas. A retirada do botão Voltar foi aplicada às telas redesenhadas da v2.
- Em Tarefas e Alarmes, a bolinha tem alvo próprio e alterna o estado. Toque no restante do cartão para abrir detalhes. Em Agenda, a linha do tempo mostra as horas à esquerda. Toque no cartão à direita para abrir o evento. Se houver mais páginas dentro de uma lista, use a vertical ou os botões.
- P2 cobre a tela em uso e restaura sua origem ao ser fechado, decidido ou expirar. Notificações chegam na faixa inferior do Descanso, acima dos seis pontos. O Bento ocupa a tela até a borda inferior, e os pontos usam contraste escuro sobre a parte clara do rosto.

## Imagens

| Prioridade | Arquivo | Decisão |
|---|---|---|
| ★ | [n01-mapa.png](nav/n01-mapa.png) | Mapa da faixa de seis telas, com os acessos a detalhes e sobreposições. |
| ★ | [n02-faixa.gif](nav/n02-faixa.gif) | GIF 480 × 480 percorre os dois lados da faixa e retorna ao Descanso. |
| ★ | [d01-descanso.png](descanso/d01-descanso.png) | Hora, data, clima ("São Paulo · 22° Limpo"), bateria, Wi-Fi, SD, faixa de agentes, dicas de borda e indicador de página |
| ★ | [a01-vazio.png](agentes/a01-vazio.png) | Nenhum agente; Bento tranquilo |
| ★ | [a02-um-trabalhando.png](agentes/a02-um-trabalhando.png) | Claude "Editando", opus, alto, há 4 s |
| ★ | [a03-varios.png](agentes/a03-varios.png) | 3 Claude e 2 Codex em estados mistos; resumo no topo ("2 trabalhando · 1 precisa de você") |
| ★ | [a04-precisa-de-voce.png](agentes/a04-precisa-de-voce.png) | Pedido pendente no topo, com o prazo correndo |
| ★ | [a10-detalhe.png](agentes/a10-detalhe.png) | Toque num job: projeto, provedor, modelo, esforço, atividade e idade. Sem ações que o contrato não tem |
| ★ | [u01-uso.png](uso/u01-uso.png) | 3 provedores. **As linhas do Claude e do Codex parecem tocáveis** (por exemplo, chevron "›" e alvo de 80 px); a do Antigravity, conforme a sua decisão |
| ★ | [u02-uso-previsao.png](uso/u02-uso-previsao.png) | Com previsão ("acaba em 2 h 10" / "chega a 64% no reset") e o semanal do modelo |
| ★ | [h01-claude.png](historico/h01-claude.png) | Mapa de calor, números-chave, seletor Claude/Codex no topo e retorno por gesto |
| ★ | [h02-codex.png](historico/h02-codex.png) | O mesmo para o Codex |
| ★ | [t01-tarefas.png](tarefas/t01-tarefas.png) | Cartões com bolinha para marcar como feita. Tocar no texto abre o detalhe. |
| ★ | [t02-tarefas-vazia.png](tarefas/t02-tarefas-vazia.png) | Nenhuma pendente; dica "Diga 'anota…'" |
| ★ | [p01-chamar.png](precisa-de-voce/p01-chamar.png) | Tela inteira na cor do provedor, projeto, anel de prazo, Bento; "Toque para ver" |
| ★ | [p02-pergunta.png](precisa-de-voce/p02-pergunta.png) | Pergunta com a opção recomendada: "Aprovar (recomendada)", "Negar", "Deixar no PC"; com mais opções, "+N opções no PC" |
| ★ | [p03-permissao.png](precisa-de-voce/p03-permissao.png) | Permissão com comando resumido (sem segredo) |
| ★ | [c01-configuracoes.png](configuracoes/c01-configuracoes.png) | Lista: Wi-Fi e Portal, Conexões, Pareamento (QR), Personagem, Som e Brilho, Tarefas e Alarmes, Armazenamento (SD), Sobre |
| ★ | [c02-conexoes.png](configuracoes/c02-conexoes.png) | **(nova)** Broker conectado ou não, Lumen online, celular online, de casa ou de fora, última mensagem |
| ★ | [c03-pareamento.png](configuracoes/c03-pareamento.png) | QR grande, sala, estado e "Revogar" afastado e discreto |
| ★ | [c04-revogar-confirmar.png](configuracoes/c04-revogar-confirmar.png) | Confirmação séria: o Lumen e o celular precisarão ler o QR de novo |
|  | [n03-uso-historico.gif](nav/n03-uso-historico.gif) | Toque em Claude, troca para Codex e retorno por gesto. |
|  | [d02-descanso-pedido.png](descanso/d02-descanso-pedido.png) | Mesmo, com um pedido pendente (borda esquerda âmbar e faixa "Precisa de você") |
|  | [d03-descanso-noite.png](descanso/d03-descanso-noite.png) | Brilho reduzido; o mínimo aceso |
|  | [a05-permissao-sem-aprovar.png](agentes/a05-permissao-sem-aprovar.png) | Sem `can_approve` (no P2, só "Deixar no PC") |
|  | [a06-privado.png](agentes/a06-privado.png) | Pedido em modo privado |
|  | [a07-erro.png](agentes/a07-erro.png) | Job com erro entre jobs normais |
|  | [a08-sem-noticia.png](agentes/a08-sem-noticia.png) | Mais de 120 s sem notícia |
|  | [a09-cheio.png](agentes/a09-cheio.png) | 8 jobs: "+N" ou páginas na vertical |
|  | [a11-detalhe-com-pedido.png](agentes/a11-detalhe-com-pedido.png) | Detalhe com o botão "Ver pedido" |
|  | [a12-tudo-concluido.png](agentes/a12-tudo-concluido.png) | "Tudo pronto" |
|  | [a13-pc-desligado.png](agentes/a13-pc-desligado.png) | Lumen fora do ar: dados esmaecidos, com a idade |
|  | [a14-textos-longos.png](agentes/a14-textos-longos.png) | Nomes com 40 caracteres e reticências |
|  | [a15-recentes-proposta.png](agentes/a15-recentes-proposta.png) | (proposta) "Terminados recentemente"; exige mudança no contrato |
|  | [u03-uso-esgotado.png](uso/u03-uso-esgotado.png) | Uma cota em 100% (vermelho, com texto) |
|  | [u04-uso-sem-dados.png](uso/u04-uso-sem-dados.png) | Lumen fora do ar ou coletando |
|  | [u05-uso-toque.png](uso/u05-uso-toque.png) | Estado pressionado da linha do Claude, antes de abrir o Histórico |
|  | [h03-sem-dados.png](historico/h03-sem-dados.png) | Primeiras semanas sem dado |
|  | [h04-legenda.png](historico/h04-legenda.png) | Como ler as cores (0%, parcial, 100%, sem dado) |
|  | [t03-tarefa-detalhe.png](tarefas/t03-tarefa-detalhe.png) | Texto inteiro, "Concluir" e "Apagar" |
|  | [t04-apagar-confirmar.png](tarefas/t04-apagar-confirmar.png) | Confirmação de apagar (some também no Lumen e no celular) |
|  | [t05-tarefas-muitas.png](tarefas/t05-tarefas-muitas.png) | Mais de uma página (na vertical) |
|  | [t06-sincronizando.png](tarefas/t06-sincronizando.png) | Alterações ainda não enviadas (sem broker), de forma discreta |
|  | [al01-alarmes.png](alarmes/al01-alarmes.png) | Lista de alarmes e lembretes, com ligar e desligar |
|  | [al02-novo-alarme.png](alarmes/al02-novo-alarme.png) | Escolher a hora com botões grandes de +/−, sem teclado |
|  | [al03-tocando.png](alarmes/al03-tocando.png) | Alarme tocando: hora grande, "Adiar 10 min" e "Parar" (alinhado ao `07-lembrete.png`) |
|  | [ag01-agenda.png](agenda/ag01-agenda.png) | Linha do tempo aprovada (opção B), com horas à esquerda e cartões tocáveis à direita. |
|  | [ag02-agenda-vazia.png](agenda/ag02-agenda-vazia.png) | "Nada na agenda hoje" |
|  | [ag03-evento-chegando.png](agenda/ag03-evento-chegando.png) | Aviso "Em 10 min: …" |
|  | [no01-chegando.png](notificacoes/no01-chegando.png) | Notificação na parte inferior do Descanso, acima dos indicadores. |
|  | [no02-silenciosa.png](notificacoes/no02-silenciosa.png) | Versão discreta |
|  | [no03-recentes-proposta.png](notificacoes/no03-recentes-proposta.png) | (proposta) Lista das últimas; a placa hoje não guarda |
|  | [m01-musica-pc.png](midia/m01-musica-pc.png) | Música tocando no PC, controlada pela placa (atualiza o `09-musica.png`) |
|  | [m02-pc-desligado.png](midia/m02-pc-desligado.png) | Sem o Lumen: controles desativados, com o motivo |
|  | [p04-so-pc.png](precisa-de-voce/p04-so-pc.png) | Sem `can_approve`: só "Deixar no PC", com o motivo |
|  | [p05-privado.png](precisa-de-voce/p05-privado.png) | Modo privado |
|  | [p06-feito.png](precisa-de-voce/p06-feito.png) | Confirmação de 2,5 s ("Enviado ao Claude") |
|  | [p07-vencido.png](precisa-de-voce/p07-vencido.png) | Prazo acabou: "Voltou para o terminal" |
|  | [p08-respondido-em-outro.png](precisa-de-voce/p08-respondido-em-outro.png) | Já respondido no celular |
|  | [p09-panico.png](precisa-de-voce/p09-panico.png) | Botão lateral segurado por 3 s: "Tudo negado" |
|  | [c05-wifi.png](configuracoes/c05-wifi.png) | Rede atual, sinal, "Configurar pelo celular" (portal `SegundaMente-Placa`, `192.168.4.1`) |
|  | [c06-portal.png](configuracoes/c06-portal.png) | Instruções do portal com QR do Wi-Fi da placa |
|  | [c07-som-brilho.png](configuracoes/c07-som-brilho.png) | Volume 0–100 (padrão 90) e brilho, com botões grandes de +/− |
|  | [c08-armazenamento.png](configuracoes/c08-armazenamento.png) | Cartão SD: espaço, montado, aviso se ausente |
|  | [c09-sobre.png](configuracoes/c09-sobre.png) | **(nova)** Versão do firmware, perfil (teste ou uso), memória livre, tempo ligado |
|  | [s01-primeiro-uso.png](sistema/s01-primeiro-uso.png) | Sem Wi-Fi e sem pareamento: passo 1 Wi-Fi, passo 2 QR no Lumen e no celular |
|  | [s02-sem-broker.png](sistema/s02-sem-broker.png) | Conectando ou sem broker, com o que ainda funciona sem ele |
|  | [s03-chave-revogada.png](sistema/s03-chave-revogada.png) | Lumen e celular desconectados até ler o QR novo |
|  | [s04-atualizando.png](sistema/s04-atualizando.png) | (proposta) Atualização de firmware: progresso e "não desligue" |
|  | [a16-varios-pagina-2.png](agentes/a16-varios-pagina-2.png) | Segunda página da lista de cinco jobs, reaproveitada da versão anterior. |
|  | [00-prancha.png](00-prancha.png) | Mapa no topo e miniaturas por família, incluindo referências aprovadas. |


| | [al04-detalhe.png](alarmes/al04-detalhe.png) | Detalhe do alarme tocado, com horário e ações. |
| | [ag04-detalhe.png](agenda/ag04-detalhe.png) | Detalhe do evento tocado em Agenda. |

## Layout e paleta

[Medidas por tela](geometria.md) registra coordenadas, tamanhos, cores e alvos. Para as telas Agentes reaproveitadas, use também a tabela de coordenadas da [referência anterior](../agentes/README.md). O indicador da faixa tem seis pontos em y=446 e o cartão de job mantém 432 × 74 px dentro do alvo de 432 × 80 px. Inter em 20 / 24 / 36 / 48 px e 80 px reservado ao relógio. Fundo #000000, marfim #F3EEE6, cinza quente #AAA6A0, divisor #33312E, superfície #1C1B19, âmbar #E99A3D e vermelho #FA494F. Codex usa #BF9AFF também em Uso e Histórico. O lilás distingue os dois provedores e se mantém legível junto ao vermelho. O Antigravity usa cinza quente e aparece só em Uso.

A prancha reúne também [Ouvindo](../02-ouvindo.png), [Pensando](../03-pensando.png), [Falando](../04-falando.png), [Tarefa anotada](../05-tarefa-anotada.png), [Personagem](../08-personagem.png), [Conversa](../conversa-voz-bento-480.png) e [Histórico da conversa](../conversa-historico-expandido-icones-480.png). As imagens e animações aprovadas continuam nas suas origens.

## Vocabulário

- Estados: **Trabalhando**, **Sua vez**, **Precisa de você**, **Concluído**, **Erro**, **Sem notícia**. O segundo espera uma nova instrução. O terceiro é um pedido bloqueante e com prazo.
- Atividades: **Lendo**, **Editando**, **Buscando**, **Rodando**, **Testando**, **Compilando**, **Esperando**.
- Tempos: **há 4 s**, **há 3 min**, **há 1 h**, prazo **m:ss**. Fontes: **Em casa** e **Fora de casa**.
- Ações: **Ver pedido**, **Aprovar**, **Negar**, **Deixar no PC**, **Concluir**, **Apagar**, **Cancelar**, **Adiar 10 min**, **Parar**, **Revogar**.

## Revisão visual

A revisão em 480 × 480 manteve Inter e a escala aprovada, abriu toda a largura dos títulos, diferenciou controles indisponíveis e separou os indicadores do rodapé de Uso. O roteiro também conferiu pedidos, erros, permissões, conteúdo longo, estados vazios, sincronização e telas sem conexão. As artes originais de voz permanecem como referências aprovadas.

## Movimento

- Faixa: 120 ms acompanhando os primeiros 96 px do dedo, depois 240 ms com desaceleração cúbica 1−(1−t)³. Cada quadro de movimento tem 30 ms. O círculo sobre o dedo é anotação do GIF.
- Uso → Histórico: demonstração com destaque pressionado de 180 ms e transições de 240 ms usando a mesma curva. O seletor reage por toque. O retorno é por gesto.
- P2: anel e prazo sincronizados em passos de 1 s. Confirmação visível por 2,5 s. Silêncio e vencimento devolvem o pedido ao terminal. Notificação comum dura aproximadamente 4 s e a silenciosa aproximadamente 2 s, como proposta de interface.
- Com movimento reduzido, faça troca instantânea, mantenha feedback estático nas pontas e preserve os tempos úteis de leitura.

## Exige contrato novo

| Tela | Dependência |
|---|---|
| a08 e a13 | Para exibir mais de 120 s, cache local do último snapshot por até 5 min com instante de recepção e idade original. Sem cache elegível, mostrar indisponibilidade. |
| a15 | Histórico por 30 min, com coleção de jobs concluídos, identidade estável e completed_at por job. |
| no03 | Retenção local sugerida das últimas 10 notificações. Se sincronizar entre dispositivos, acrescentar identificador estável e timestamp de origem. |
| p08 | Resultado autoritativo por request_id, com origem da resposta (placa ou celular). O desaparecimento do pendente sozinho não identifica origem. |
| p09 | Botão lateral precisa de semântica de lote e confirmação autoritativa de quantos pedidos foram negados. O contrato atual expõe só o pedido mais antigo. |
| p02 | O contrato valida aprovação recomendada; para mostrar o rótulo textual da opção, o produtor precisa expor essa opção em campo dedicado ou documentar um dos campos existentes para esse fim. |
| s04 | Integração de atualização com estado da etapa, bytes totais e gravados, falha e confirmação do firmware ativo. |

## Limites

Os PNGs e GIFs são referências, sem validação no AMOLED. Diagramas e artes foram compostos com dados ilustrativos. O QR desenhado é reserva visual sem credencial ou Wi-Fi operacional. Use a chave gerada e o payload real para a implementação. Telas de relatório usam dados fictícios e não implicam disponibilidade de campos adicionais.

A aprovação cobre o desenho. A retenção opcional e as demais extensões de contrato ficam fora da primeira implementação.
