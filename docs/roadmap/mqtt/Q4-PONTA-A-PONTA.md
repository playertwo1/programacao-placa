# Q4 — Ponta a ponta e limpeza

**Estado:** Condicional a CPQ2 e CPQ3. **Checkpoint:** CPQ4. **Índice:** [MQTT](../MQTT.md).

**Resultado:** os três aparelhos funcionam juntos, inclusive quando um fica desligado, e o que sobrou do caminho antigo foi apagado.

**Pré-requisito:** CPQ2 e CPQ3 aprovados.

## Subfases
- [ ] **Q4.1** Roteiro de teste com os três ligados: 10 tarefas criadas, concluídas e apagadas alternando aparelho; registrar tempos.
- [ ] **Q4.2** Recuperação: desligar o celular, mexer em 3 tarefas na placa e no Lumen, religar e conferir que ele recebe tudo pelos tópicos retidos.
- [ ] **Q4.3** Revogar na placa e confirmar que Lumen e app param de decifrar até ler o QR novo.
- [ ] **Q4.4** Relay: apagar a rota `/v1/bridge` e o `handleBridge` do Worker (`relay/src/index.js`) e os casos dela em `tools/relay/test_rotas_locais.mjs`; publicar com `wrangler deploy` (com o OK do usuário).
- [ ] **Q4.5** Apagar os protótipos que o Lumen substituiu: `tools/lumen_bridge/` e as rotas de bridge do `tools/tokenserver/`.
- [ ] **Q4.6** Atualizar README e ROADMAP deste repositório e os docs F16/L9 dos apps.

## Aceite (CPQ4)
- 10 de 10 operações de tarefa convergem nos três aparelhos em menos de 5 s.
- Nenhuma tarefa duplicada nem perdida após o teste de recuperação.
- `/v1/bridge/<sala>` responde 404 no Worker publicado.

## Início da sessão de 28/11/2026

- Lumen 0.7.34 em execução. F17-07 em validação, com pareamento do S25 já confirmado na sessão anterior. CPQ2, CPQ3 e CPQ4 continuam abertos.
- Após o responsável reconectar a placa, a COM7 voltou a aparecer. `ping` OK; `!h mqtt` trouxe `connected=1`, `rx=142`, `tx=24`, `unsynced=0` e `tombstones=0`. Referência antes da Q4.1: 27 tarefas (4 pendentes) e 12 memórias.
- Q4.1, primeira criação pelo Lumen: a COM7 observou a lista durante 260 s. O título sintético solicitado não foi encontrado nessa janela. A origem ainda precisa confirmar que salvou a tarefa e quando o S25 a recebeu. Sem essa confirmação, não há medição de latência nem resultado conclusivo da tentativa.
- Utilitários MQTT migrados para `tools/harness/`. Sintaxe validada e teste simulado confirmou a transferência do código ao clipboard sem eco e o descarte do texto bruto de erro. Configuração do broker e cópia do código real ficaram NOT_RUN.
- Retomada: o responsável informou que concluiu a primeira criação no Lumen. A COM7 confirmou uma ocorrência do título sintético 04A, com 28 tarefas (5 pendentes), `connected=1`, `rx=199`, `tx=24` e zero alterações por enviar. A entrega à placa foi confirmada em consulta posterior; sua latência não foi medida.
- O responsável confirmou que a tarefa 04A apareceu no S25 em até 5 s após salvar no Lumen. Entrega Lumen → S25 verificada por observação do responsável. O tempo Lumen → placa segue sem medição.
- Tarefa 04A concluída no Segunda Mente. O responsável confirmou a conclusão no Lumen; leitura posterior da COM7 retornou uma ocorrência com estado concluído, 28 tarefas (4 pendentes) e `connected=1 rx=259 tx=24 unsynced=0 tombstones=0`. Convergência funcional PASS; latência desta operação não informada.
- O responsável confirmou a conclusão S25 → Lumen em até 5 s. Depois excluiu apenas a tarefa sintética 04A no Lumen e confirmou a remoção no S25 em até 5 s. Leitura posterior da COM7 confirmou zero ocorrências da 04A, 27 tarefas (4 pendentes) e 12 memórias, as contagens de referência. MQTT conectado, `rx=275 tx=24 unsynced=0 tombstones=0`. O tempo da exclusão até a placa não foi medido.
- Tarefa Bravo criada por voz na placa. A COM7 confirmou uma ocorrência do marcador Bravo, 28 tarefas (5 pendentes). O responsável relatou “5 s”, ainda sem especificar se observou os dois destinos.
- O responsável confirmou criação da Bravo pela placa → Lumen e S25 em 5 s. Na operação seguinte, confirmou conclusão Lumen → S25 em até 5 s. A COM7 conferiu a Bravo concluída e 28 tarefas (4 pendentes); a latência da conclusão até a placa não foi medida.
- Exclusão da Bravo pelo S25: o responsável confirmou remoção no Lumen em até 5 s. FAIL S25 → placa nesta tentativa: a Bravo continuava concluída na lista da COM7 em duas leituras, com 28 tarefas (4 pendentes) e 12 memórias. MQTT conectado, `rx=306 tx=25 unsynced=0 tombstones=0`. Nenhuma exclusão manual na placa.
