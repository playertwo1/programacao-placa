# P3 — Ritmo e cota semanal do modelo

**Estado:** Implementada e validada na placa com dados fixos em 27/11/2026. Aceite com Lumen real: `NOT_RUN`. **Checkpoint:** CPP3. **Índice:** [VIBEPULSE](../VIBEPULSE.md).

**Resultado:** na tela Uso, cada provedor diz se está no ritmo, se vai acabar antes do reset (e quando) ou quanto ainda dá para acelerar; o Claude ganha a linha semanal do modelo mais pesado (Opus/Sonnet).

**Pré-requisito:** CPP0. Lumen com a L11.3 (campos de previsão em `/api/tokens` e no relay `/v1/usage`).

## Subfases
- [x] **P3.1** `parse_usage_json`: ler `claudeForecastState`/`codexForecastState`, `...PctAtReset`, `...PaceFactor`, `...At`, `...OffsetMin` e `claudeModelWeekPct/ResetMin/Label`; campos ausentes = sem previsão (compatível com o Lumen antigo e o relay).
- [x] **P3.2** Textos em pt-BR, como os do VibePulse (`usage_presenter.c`):
  - `collecting` → "aprendendo o ritmo";
  - fator ≥ 1,1 → "dá para acelerar x,x×";
  - fator 1,0 → "no ritmo";
  - acaba antes → "acaba <dia hh:mm> · <x> antes";
  - acaba no reset → "acaba no reset";
  - indisponível → nada.
- [x] **P3.3** Quando a cota acaba antes do reset, a contagem do cartão passa de "zera em" para "acaba em".
- [x] **P3.4** Linha extra no cartão do Claude com o semanal do modelo (`OPUS · SEM.`), só quando o campo vier.
- [x] **P3.5** Capturas de `!h ui usage_forecast_preview` e de `!h ui usage` com os dados reais disponíveis.

## Aceite (CPP3)
- Com o Lumen novo: a frase de ritmo aparece depois de ~90 min de uso e muda quando o ritmo muda.
- Com o Lumen antigo ou pelo relay: a tela fica como hoje, sem erro.

## Evidência em 27/11/2026

- **P3.1** `PROTOCOLO.md` e `hub.c` usam `ForecastState`, `PctAtReset` e `PaceFactor` numéricos para o ritmo até o reset, `At` em segundos Unix e `OffsetMin` em minutos para esgotamento. `claudeModelWeekPct`, `claudeModelWeekResetMin` e `claudeModelWeekLabel` alimentam o semanal do modelo. A prévia e os leitores HTTP local e relay compartilham o parser.
- **P3.2–P3.5** COM7, `ui`, `swipe` e `snap`: [previsão fixa](capturas/uso-previsao.png) com esgotamento, “acaba em”, semanal do Opus e margem de 1,6×; [rolagem até Antigravity](capturas/uso-previsao-rolagem.png); [Uso real pelo relay](capturas/uso-real-p3.png) com a apresentação de sempre quando os campos estão ausentes.
- Build ESP-IDF 6.1.1 e gravação COM7 a 921600 verificados. `esp_idf_size`: DIRAM 117.874 → 117.874 B, RAM externa estática 50.096 → 50.384 B desde a P1. `ping`, `tasks` e `memories` responderam com 14 tarefas e 12 memórias preservadas.
- **CPP3 real:** `NOT_RUN` até a L11.3. O tempo de aprendizado e a mudança de previsão acompanhando o uso real dependem dos dados do Lumen.
