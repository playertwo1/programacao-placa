# Referências do refinamento do Bento

Telas individuais em 480 × 480 px. As pranchas reúnem estados relacionados para aprovação. As datas, contas, contagens e nomes de exemplo são ilustrativos.

| Prancha | Conteúdo |
|---|---|
| [Mapa de navegação](00-mapa.png) | Uso, Agentes, Descanso, Tarefas, Alarmes e Agenda. A segunda linha mostra os acessos a detalhes e Ajustes. |
| [Agentes](01-agentes.png) | Sessão aberta, histórico com e sem microSD e detalhes dos três resultados finais. |
| [Tarefas](02-tarefas.png) | Concluídas recolhidas ou expandidas, edição, recorrência, conflito, aviso e exclusão. |
| [Alarmes](03-alarmes.png) | Lista, edição, repetição mensal, toque, limite de adiamentos e preferências. |
| [Agenda](04-agenda.png) | Hoje, 7 dias, mês, atrasados, edição, série, offline, conflito, aviso e exclusão. |
| [Ajustes](05-ajustes.png) | Orientação, relógio econômico, sons, volume, calendários e conexão pelo Lumen. |
| [Resultados dos agentes](06-movimento.png) | Três expressões do Bento e a origem no relógio econômico. |

O [Descanso](ds01-descanso.png) mostra apenas o ícone de Wi‑Fi à esquerda. À direita, as contagens de Claude em âmbar, Codex em violeta e Antigravity em verde ficam junto da bateria. Os números representam agentes em atividade naquele momento. As animações usam a cor do agente e a expressão e o texto indicam o resultado.

## Movimento

- [Navegação horizontal](mv05-navegacao.gif) · 240 ms por troca, com desaceleração cúbica. O gesto move a faixa na mesma direção do dedo.
- [Concluído](mv01.gif), [Falhou](mv02.gif) e [Cancelado](mv03.gif) · 3 s por sessão, entrada de aproximadamente 240 ms. Na falha, o Bento abaixa após aparecer. Um toque avança a fila no produto.
- [Fila e retorno ao relógio](mv04-fila-e-retorno.gif) · Acorda para mostrar três resultados em ordem e volta ao relógio. O loop é uma convenção da prévia. Na placa, a fila termina quando os resultados forem exibidos.

## Revisão visual

- **Polish:** cartões com bordas e hierarquia compartilhadas. A bolinha conclui a tarefa e o cartão abre a edição. O interruptor do alarme fica separado do cartão.
- **Typeset:** Inter mantida. Títulos de tela de 35 px, títulos de cartão de 23 px e metadados geralmente de 18–19 px. Símbolos críticos como chevrons, ícone de Wi‑Fi e setas do mapa usam traços desenhados.
- **Animate:** o movimento horizontal dá continuidade à navegação. O rosto do Bento, a expressão e o texto concentram a atenção no resultado.
- **Critique:** hora, título e ações ficaram visíveis sem rolagem nas telas de alerta. Cartões, seletores e formulários com mais conteúdo pressupõem rolagem vertical. Validar na placa o toque nos controles compactos, especialmente datas do mês, seleção de sons e abas, além de contraste, rotação e retorno à tela anterior. As imagens ilustram os fluxos e as configurações.

As regras funcionais completas estão na [spec do refinamento](../../../roadmap/REFINAMENTO-BENTO.md).
