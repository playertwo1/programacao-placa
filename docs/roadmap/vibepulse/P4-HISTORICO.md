# P4 — Histórico (mapa de calor)

**Estado:** Implementada com dados fixos. CPP4 real: NOT_RUN (L11.4). **Checkpoint:** CPP4. **Índice:** [VIBEPULSE](../VIBEPULSE.md).

**Resultado:** deslizando a partir da tela Uso, uma tela por provedor mostra 20 semanas × 7 dias com o pico diário da cota (vermelho = dia que chegou a 100%), a sequência de dias programando, semanas no máximo, pico médio e dias no máximo.

**Pré-requisito:** CPP0. Lumen com a L11.4 (`GET /api/max-tracker` v1).

## Subfases
- [x] **P4.1** `hub.c`: buscar `/api/max-tracker` a cada 5 min (espera crescente até 30 min) e guardar a última resposta em `/data/max-tracker.json`, para a tela abrir com dado mesmo sem o PC. Consulta LAN em `hub.c`, intervalo de 5 min e recuo de até 30 min. A última resposta válida é mantida via `persist_save` e carregada na inicialização; consulta e cache com dados reais ficam para a L11.4.
- [x] **P4.2** Tela com grade 20 × 7 (células de ~18 px, alinhada na segunda-feira), rampa de cor por provedor, vermelho para 100%, cinza em 3 níveis para dias com atividade sem cota, legenda e quatro números (sequência, semanas no máximo, pico médio, dias no máximo). Grades de [Claude](capturas/p4-claude.png) e [Codex](capturas/p4-codex.png). As 140 posições de cada captura foram comparadas com o fixture para os picos de 100% e os dias sem cota.
- [x] **P4.3** Navegação: deslizar à esquerda em Uso → Histórico Claude → Histórico Codex; "Voltar" no topo. No COM7, deslizar sobre os cartões de [Uso](capturas/p4-volta-uso.png) abriu o [Histórico](capturas/p4-a-partir-do-uso.png). O gesto Claude → Codex e os toques em Voltar também foram exercitados.
- [x] **P4.4** Desenho leve: grade desenhada uma vez por atualização (não por quadro), sem passar da regra de RAM da etapa R. A imagem RGB565 ocupa 135.520 B na PSRAM e é montada ao abrir, trocar de provedor ou receber dados novos.
- [x] **P4.5** Captura `!h ui history` com o fixture do VibePulse (`sim-fixtures`) adaptado. `ui history`, `swipe`, `tap` e `snap` no COM7; 4 PNGs de 480×480.

## Evidência da placa

- Build ESP-IDF 6.1.1 e flash COM7 a 921600 concluídos.
- DIRAM: 117.922 B, 48 B acima da referência de 117.874 B. A P2 já usava 32 B adicionais. Os 16 B da P4 cobrem o controle da UI, a revisão dos dados e o gesto; a grade e os dados ficam na PSRAM.
- `ping` OK, `mqtt selftest` 9/9. A placa manteve 14 tarefas e 12 memórias.

## Aceite (CPP4)
- A grade bate com o `max-tracker.json` do Lumen em 5 dias conferidos à mão.
- A tela abre em menos de 300 ms e não pisca.
