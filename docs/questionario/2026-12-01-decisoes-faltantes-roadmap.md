# Decisões faltantes do roadmap
Status: concluído · Início: 2026-12-01 · Sessões: 2026-12-01
Objetivo: fechar as decisões em aberto do ROADMAP.md que são do Rafael, para destravar a próxima frente.
Por quê: "me faça um questionário com as decisões faltantes" (depois de ver o que há pela frente no roadmap).
Fora de escopo: testes presenciais com a placa (dependem só de o Rafael estar com ela).
Combinado: umas 8 a 10 perguntas · ritmo normal · nada delegado ainda

## Contexto
- Cópia local 22 commits atrás de `origin/main`, com alterações não commitadas (README, ROADMAP, hub.c, main.c, descanso_eco.c etc.) — fonte: `git status` da sessão
- `docs/roadmap/DOIS-FIRMWARES.md` só existe em `origin/main`; ordem já decidida lá: Orbit antes do Habitat — fonte: `git show origin/main:docs/roadmap/DOIS-FIRMWARES.md`
- Decisões abertas listadas no ROADMAP.md: R3.5, R4.1, V9.3, U1.2, V12 — fonte: ROADMAP.md, seção 3

## Decisões
### D1 - Frente prioritária
- Pergunta: qual frente do roadmap vem primeiro agora
- Decisão: Dois firmwares, começando pelo Orbit
- Por quê: não dito além da escolha
- Descartado: U3 (Uso confiável), fechar o que já está pronto (MQTT, VibePulse, Firmware enxuto), Refinamento do Bento na placa

### D2 - Sincronizar a cópia local
- Pergunta: como tratar a cópia local (22 commits atrás, alterações não commitadas) antes do F0
- Decisão: commitar o local em partes e integrar com origin/main
- Por quê: nada se perde e o F0 parte do código atual
- Descartado: branch separado partindo de origin/main (deixa descanso_eco e U3 fora do F0); só atualizar a documentação (adia o conflito)

### D3 - Build do dia a dia (R3.5)
- Pergunta: build de uso ou de teste fica gravado no dia a dia
- Decisão: decidir depois, com os tamanhos medidos no F0
- Por quê: decisão com números
- Descartado: nenhum por enquanto

### D4 - Imagens de referência (R4.1)
- Pergunta: quais das ~30 imagens novas de docs/design/referencias/ entram no repositório
- Decisão: "as aprovadas e o que faltar escreva um prompt para o codex criar"
- Por quê: manter o histórico das referências e completar as que faltam
- Descartado: só as usadas pelo firmware; nenhuma

### D5 - Calendário definitivo (V9.3)
- Pergunta: o Google Agenda é o calendário definitivo da placa
- Decisão: sim, Google Agenda
- Por quê: o Segunda Mente já tem a fase google-agenda-tasks-bento
- Descartado: outro calendário; decidir depois

### D6 - Coleta do uso no PC (U1.2)
- Pergunta: como coletar o uso de Claude e Codex no PC
- Decisão: o Lumen coleta sempre e publica por MQTT, sem tarefa agendada
- Por quê: menos peças e já serve à U3
- Descartado: tarefa agendada do Windows (duplica o Lumen); decidir na U3

### D7 - Controle da casa (V12)
- Pergunta: controle real da casa pela placa (ha_url e ha_token)?
- Decisão: fora por enquanto
- Por quê: o Habitat/Casa Viva dos Dois firmwares já cobre a casa e evita guardar o token na placa
- Descartado: ligar agora; decidir depois

### D8 - Momento da U3
- Pergunta: quando fazer a U3 (Uso confiável com contas separadas)
- Decisão: logo após F0 e F1, antes de O1
- Por quê: F0/F1 não mudam a tela; a U3 corrige o Uso antes de o Orbit ocupar a placa
- Descartado: só depois do O6; antes de tudo (contraria D1)

## Próximos passos
- Prompt do Codex para as referências que faltam: docs/prompts/codex-referencias-faltantes.md
- Configurar a URL ICS privada no Worker (`npx wrangler secret put GCAL_ICS_URL`); só o Rafael tem a URL
- Levantar quais referências faltam e escrever o prompt para o Codex criá-las (depois do questionário)

## Em aberto
- R3.5 (build do dia a dia) · bloqueia: não · decidir quando: F0 medir a RAM dos dois alvos · depende de: medição
