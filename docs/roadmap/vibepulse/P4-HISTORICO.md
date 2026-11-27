# P4 — Histórico (mapa de calor)

**Estado:** Não iniciada. **Checkpoint:** CPP4. **Índice:** [VIBEPULSE](../VIBEPULSE.md).

**Resultado:** deslizando a partir da tela Uso, uma tela por provedor mostra 20 semanas × 7 dias com o pico diário da cota (vermelho = dia que chegou a 100%), a sequência de dias programando, semanas no máximo, pico médio e dias no máximo.

**Pré-requisito:** CPP0. Lumen com a L11.4 (`GET /api/max-tracker` v1).

## Subfases
- [ ] **P4.1** `hub.c`: buscar `/api/max-tracker` a cada 5 min (espera crescente até 30 min) e guardar a última resposta em `/data/max-tracker.json`, para a tela abrir com dado mesmo sem o PC.
- [ ] **P4.2** Tela com grade 20 × 7 (células de ~18 px, alinhada na segunda-feira), rampa de cor por provedor, vermelho para 100%, cinza em 3 níveis para dias com atividade sem cota, legenda e quatro números (sequência, semanas no máximo, pico médio, dias no máximo).
- [ ] **P4.3** Navegação: deslizar à esquerda em Uso → Histórico Claude → Histórico Codex; "Voltar" no topo.
- [ ] **P4.4** Desenho leve: grade desenhada uma vez por atualização (não por quadro), sem passar da regra de RAM da etapa R.
- [ ] **P4.5** Captura `!h ui history` com o fixture do VibePulse (`sim-fixtures`) adaptado.

## Aceite (CPP4)
- A grade bate com o `max-tracker.json` do Lumen em 5 dias conferidos à mão.
- A tela abre em menos de 300 ms e não pisca.
