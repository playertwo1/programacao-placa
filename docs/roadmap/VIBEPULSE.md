# Etapa: Agentes e cotas no estilo VibePulse

**Estado:** P0 concluída em 27/11 (contrato); P1 a P4 validadas com dados fixos; P5 implementada na placa com CPP5 real pendente; P6 não iniciada. Atualizado em 28/11/2026.

**Objetivo:** a placa mostra quais agentes (Claude Code, Codex) estão trabalhando, avisa em tela cheia quando um deles precisa de você e deixa responder ali mesmo, prevê quando a cota acaba e mostra o histórico de picos — em casa e fora de casa. A parte que lê os agentes e segura as perguntas fica no Lumen (L11 do `coucou`); o celular também recebe o alerta (F17 do `segundamente`).

**Base:** ideias e algoritmos do [VibePulse](https://github.com/niclasvestlund-YT/vibepulse) (MIT, © 2026 Niclas Vestlund), estudados em 27/11 na versão 1.5.0. Código adaptado leva a origem e a licença no cabeçalho. A aparência segue a da nossa placa (Inter, âmbar, AMOLED preto), não a dele. **Contrato:** [PROTOCOLO.md — Agentes e cotas](mqtt/PROTOCOLO.md#agentes-e-cotas-etapa-p-ideias-do-vibepulse).

Este arquivo é só um índice. Para trabalhar numa fase, leia apenas o documento dela.

| Fase | Resultado | Checkpoint | Estado | Documento |
|---|---|---|---|---|
| P0 | Contrato dos tópicos e formatos de agentes, pedido, decisão, previsão e histórico | CPP0 | Concluída 27/11 | [PROTOCOLO.md](mqtt/PROTOCOLO.md#agentes-e-cotas-etapa-p-ideias-do-vibepulse) |
| P1 | Faixa "agentes trabalhando agora" em todas as telas | CPP1 | Validada com dados fixos; L11.1 pendente | [P1 — Agentes agora](vibepulse/P1-AGENTES-AGORA.md) |
| P2 | NEEDS YOU em tela cheia, com resposta pela placa | CPP2 | Validada com dados fixos; L11.2 pendente | [P2 — NEEDS YOU](vibepulse/P2-NEEDS-YOU.md) |
| P3 | Previsão de ritmo e semanal do modelo mais pesado na tela Uso | CPP3 | Validada com dados fixos; L11.3 pendente | [P3 — Ritmo](vibepulse/P3-RITMO.md) |
| P4 | Tela Histórico com o mapa de calor de 20 semanas | CPP4 | Validada com dados fixos; L11.4 pendente | [P4 — Histórico](vibepulse/P4-HISTORICO.md) |
| P5 | Tudo isso fora de casa, pelo MQTT | CPP5 | NOT_RUN (Q0 e L11.5) | [P5 — Qualquer rede](vibepulse/P5-QUALQUER-REDE.md) |
| P6 | Validação física com Claude Code e Codex de verdade | CPP6 | Condicional a CPP2 e CPP5 | [P6 — Validação](vibepulse/P6-VALIDACAO.md) |

**Ordem:** P1 e P3 podem ser implementadas com dados fixos. O aceite real depende da subfase correspondente da L11 do Lumen, indicada em cada arquivo.

## Regras da etapa
- Silêncio nunca aprova: sem resposta, vencido ou erro, a pergunta volta ao terminal.
- A placa só oferece "Aprovar" quando o Lumen mandar `can_approve`; ela nunca decide sozinha o que é seguro.
- Nenhum caminho completo, texto de comando com segredo ou token aparece na placa, no celular ou no broker.
- Cada checkpoint fechado vira um commit no main, com a evidência no arquivo da fase.
