# Telas do Orbit que podem vir para a placa

Volta ao [bloco O](O-ORBIT.md). Levantamento de 02/12/2026 em `orbit-pj` (`web/src/nav.ts`, `web/src/pages/`, `docs/roadmap/CELULAR.md`). A placa é um visor de mesa de 480 × 480: mostra e acompanha, sem digitar texto longo e sem voz (D7).

**Regra de privacidade do contrato v1** ([ORBIT-SUMMARY-v1](contratos/ORBIT-SUMMARY-v1.md)): a placa só recebe contagens e horários. Nome de cliente, texto de mensagem, telefone, valor e empresa **não** atravessam. Hoje o app do celular recebe nome e texto (C1 do Orbit), mas por um endpoint autenticado pelo Tailscale. Uma tela de mensagens com texto na placa **exige um contrato v2 e uma decisão de privacidade de Rafael**; as referências cobrem as duas variantes (v1 sem texto e v2 com texto) para decidir vendo.

## Páginas do Orbit e o que vira tela

| Página do Orbit | Vira tela na placa? | Dado necessário | Contrato v1 |
|---|---|---|---|
| Hoje / Início V3 (resumo, "Agora", fila) | **Sim: Início do Trabalho** (já no simulador) | contagens, próximo retorno e compromisso | cobre |
| Hoje: próximos follow-ups e agenda de hoje | **Sim: Follow-ups e Agenda** | hora, título, dia inteiro/sem hora | coberto por [ORBIT-AGENDA-v1](contratos/ORBIT-AGENDA-v1.md) (`GET /api/device/agenda`) |
| Radar de relacionamento | **Sim: Radar** | crítico, atenção, observar | cobre |
| Conversas | **Sim: Mensagens**, em duas variantes | v1: contagem e idade; v2: nome e prévia | v1 cobre a contagem; texto exige v2 |
| Avisos (Notificações/Mais) | **Sim: Central de avisos** | contagem por tipo e hora do último | cobre as contagens; hora do último é novo |
| Envios (Outbox) | **Sim: Envios** | agendados hoje, falhas | falhas cobre; agendados é novo |
| Automações | **Sim: Saúde do Orbit** | falhas, última execução | falhas cobre |
| Tarefas / Meu Dia (C2 concluída, C3 não) | **Sim: Meu Dia** = Tarefas do Trabalho (D4) | tarefas sem cliente, ordem, alarme, adiar | **fora do v1**: é o O5, com API própria |
| Oportunidades (Pipeline) | **Sim: Pipeline** | contagem por etapa | novo (só contagens) |
| Metas | **Sim: Metas** (só percentuais, sem valores) | progresso e ritmo da meta | novo, sem valores em reais |
| Relatórios / Resumo semanal | Talvez: **Resumo da semana** | contagens da semana | novo, se o Orbit já calcular |
| Agentes (execuções da IA do Orbit) | Não agora: cabe no Habitat | — | — |
| Clientes, Empresas (360), Orbit IA, Salas, Login, Ajuda, Configurações de IA | **Não**: dado de cliente, texto livre ou digitação | — | — |
| Celular C4 (Alarmes) | Reaproveita **Alarmes** da placa; alarme do Meu Dia vem no O5 | — | — |

## Como entram na navegação

A faixa tem 6 pontos hoje. Proposta para o Trabalho: **Início · Mensagens · Meu Dia · Agenda · Alarmes · Mais**, com **Mais** abrindo uma grade (Radar, Pipeline, Metas, Envios, Saúde, Avisos, Configurações). Isso é uma proposta para o Codex desenhar e o Rafael aprovar vendo.

## Ordem sugerida de implementação

1. Início (feito no simulador com fixtures) → Mensagens v1 → Saúde → Radar.
2. Contrato v1.1 com a lista de horários → Follow-ups e Agenda.
3. O5 → Meu Dia.
4. Pipeline, Metas, Envios, Avisos e Resumo da semana, conforme o Orbit exponha os números.
