# P3 — Ritmo e cota semanal do modelo

**Estado:** Não iniciada. **Checkpoint:** CPP3. **Índice:** [VIBEPULSE](../VIBEPULSE.md).

**Resultado:** na tela Uso, cada provedor diz se está no ritmo, se vai acabar antes do reset (e quando) ou quanto ainda dá para acelerar; o Claude ganha a linha semanal do modelo mais pesado (Opus/Sonnet).

**Pré-requisito:** CPP0. Lumen com a L11.3 (campos de previsão em `/api/tokens` e no relay `/v1/usage`).

## Subfases
- [ ] **P3.1** `parse_usage_json`: ler `claudeForecastState`/`codexForecastState`, `...PctAtReset`, `...PaceFactor`, `...At`, `...OffsetMin` e `claudeModelWeekPct/ResetMin/Label`; campos ausentes = sem previsão (compatível com o Lumen antigo e o relay).
- [ ] **P3.2** Textos em pt-BR, como os do VibePulse (`usage_presenter.c`):
  - `collecting` → "aprendendo o ritmo";
  - fator ≥ 1,1 → "dá para acelerar x,x×";
  - fator 1,0 → "no ritmo";
  - acaba antes → "acaba <dia hh:mm> · <x> antes";
  - acaba no reset → "acaba no reset";
  - indisponível → nada.
- [ ] **P3.3** Quando a cota acaba antes do reset, a contagem do cartão passa de "zera em" para "acaba em".
- [ ] **P3.4** Linha extra no cartão do Claude com o semanal do modelo (`OPUS · SEM.`), só quando o campo vier.
- [ ] **P3.5** Captura `!h ui usage` com um conjunto fixo de previsões.

## Aceite (CPP3)
- Com o Lumen novo: a frase de ritmo aparece depois de ~90 min de uso e muda quando o ritmo muda.
- Com o Lumen antigo ou pelo relay: a tela fica como hoje, sem erro.
