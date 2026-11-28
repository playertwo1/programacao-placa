# Revisão do assistente de voz a partir de projetos de referência
Status: concluído · Início: 2026-11-26 · Sessões: 2026-11-26
Objetivo: a placa na mesa vira assistente de voz primeiro e, depois, central da mesa — personagem como rosto do assistente, painel dos agentes (Claude Code e Codex) e relógio completo —, com ponte de voz ao Lumen e um relay na Cloudflare do usuário. Revisa decisões de [2026-11-26-assistente-de-voz.md](2026-11-26-assistente-de-voz.md).
Por quê: "antes de continuar as próximas etapas tem alguns githubs para vermos e tirar o máximo de proveito".
Sucesso: sem meta de tempo de resposta; a tela mostra o progresso (D23).
Fora de escopo: palavra de ativação (D12, mantida); o que está em Ideias guardadas.
Combinado: estimadas 10 a 12 perguntas, feitas 13 · ritmo normal · numeração continua do registro anterior (D19 em diante); revisões de D1–D18 ganham a linha Status lá.

## Contexto
- esp32-pager (MIT, Waveshare 2.16 quadrada, ESP-IDF 5.5 + LVGL + ESP-Brookesia): segurar para falar no botão lateral (GPIO18, ativo em nível baixo), programa no Windows (Python/FastAPI) com Faster-Whisper local (~1,4 GB) e resposta por Edge-TTS ou SAPI, pareamento por código de 6 dígitos, conexão WSS com TLS, aprovação de ações de agentes (Codex, Claude, Cursor via ACP) com níveis de risco L0–L3, telemetria de CPU/GPU do PC — fonte: README de github.com/LjfsGitHub/esp32-pager
- esp32-agent-dashboard (MIT, tela redonda 466×466, USB serial): avisa quando o agente devolve a vez; a cor segue o estado (apagado parado, verde-azulado trabalhando, dourado sua vez); hook do Claude Code → daemon → JSON pela serial — fonte: README e PROTOCOL.md de github.com/Caldis/esp32-agent-dashboard
- clawdmeter-plus (Waveshare 2.16, licença não declarada — NOASSERTION; fork do Clawdmeter): limites de uso do Claude Code (5 h e semanal), clima pelo open-meteo sem chave, pontos de saúde de agentes em tmux, cumprimento em voz duas vezes por dia, daemon macOS por Bluetooth LE — fonte: README de github.com/sorryhumans/clawdmeter-plus
- bento (MIT, C++17, v0.3.0, adaptador para a Waveshare 2.16 via PlatformIO): 4 personagens, 10 estados (inclusive Listening, Thinking, Speaking, Sleeping), boca guiada pelo nível da fala, desenha num buffer RGB565 sem alocação — fonte: README de github.com/prabhavalabs/bento. Esforço de portar para ESP-IDF + LVGL: não verificado.
- ESP32-S3-LVGL-Clock (Apache-2.0, Waveshare 2.16): relógio, papel de parede do clima, fotos, vídeo e música pelo cartão TF, alarme, calendário, rotação automática; configuração por ponto de acesso aberto e página em 192.168.4.1 — fonte: README de github.com/maxiumlee/ESP32-S3-LVGL-Clock
- esp-harness (MIT, Waveshare 2.16): protocolo de console OK/ERR/EVT, comandos `tap`/`swipe`/`?dump`, captura de tela pela serial, simulador LVGL no PC e regressão visual; firmware Aurora com 20 cenas — fonte: README de github.com/Caldis/esp-harness
- VibePulse v1.5.0 (suporta a 2.16 quadrada): cota de Claude Code e Codex, alerta "NEEDS YOU" respondível na tela, serviço local tokenserver; relays opcionais num Cloudflare Worker da conta do próprio usuário, só com conexões HTTPS de saída, criptografia de ponta a ponta no relay de interação; o painel prefere a rede local e cai para o Worker quando ela falha — fonte: cópia local, docs/relay.md e docs/interaction-relay.md
- Teste da V0 na placa: a tela de Wi-Fi conectou e guardou a rede nova; 2 perguntas respondidas com total de 8866 ms e 6040 ms (transcrição 5487 ms e 2339 ms); 41 falhas de desenho da tela com ESP_ERR_NO_MEM (sem memória interna para o buffer do SPI) durante as chamadas — fonte: log serial da placa capturado em 2026-11-26
- Cloudflare Workers grátis: Durable Objects em SQLite liberados desde 2025-04-07, 100 mil pedidos por dia, 5 GB no total; o que passa do limite falha com erro — fonte: developers.cloudflare.com/durable-objects/platform/limits e changelog 2025-04-07-durable-objects-free-tier
- Não verificado: se o backend do ChatGPT aceita chamadas vindas de IPs da Cloudflare; limite de corpo do Worker para ~128 KB de áudio; preços e cotas da Cloudflare; termos de uso.

## Decisões
### D19 - Ideias que entram
- Pergunta: quais ideias dos projetos entram na placa (ponte de voz com o PC, painel dos agentes, personagem animado, relógio completo); as desmarcadas iriam para ideias guardadas.
- Decisão: as quatro entram — ponte de voz com o PC (esp32-pager), painel dos agentes (esp32-agent-dashboard, VibePulse, clawdmeter-plus), personagem animado (bento) e relógio completo (ESP32-S3-LVGL-Clock).
- Por quê: tirar o máximo de proveito dos projetos.
- Descartado: deixar alguma como ideia guardada.

### D20 - Ferramentas de teste do esp-harness
- Pergunta: não feita
- Decisão: adotar a ideia do esp-harness de comandos pela USB para tirar foto da tela e simular toques, para o Claude testar as telas sem depender do usuário.
- Por quê: ferramenta de desenvolvimento, não muda o que o usuário vê.
- Descartado: nenhuma alternativa sensata
- Decidido por: Claude, padrão (vete se errado)

### D21 - O que vem primeiro
- Pergunta: com painel, personagem e relógio entrando, qual é a função principal da placa e o que vem primeiro.
- Decisão: assistente de voz primeiro, como na D1 (resposta rápida, conversa, tarefas); painel dos agentes, personagem e relógio completo entram depois.
- Por quê: a V0 já está quase aprovada e a D1 pediu o assistente.
- Descartado: central da mesa em páginas desde já (muito trabalho antes de algo ficar completo); painel dos agentes primeiro (a voz ficaria para depois).

### D22 - Token do ChatGPT no relay, se o teste passar (revisa D14, 2026-11-26)
- Fato novo: o VibePulse mostra um relay num Cloudflare Worker da conta do próprio usuário, só com conexões de saída; o token na placa dá acesso à conta inteira.
- Pergunta: o token da conta do ChatGPT vai para um relay na Cloudflare do usuário ou continua na placa (D14).
- Decisão: primeiro testar se o backend do ChatGPT aceita chamadas vindas da Cloudflare. Se aceitar, o token de renovação mora no relay e a placa guarda só uma chave própria do relay, revogável. Se o teste falhar, continua a D14 (token na placa).
- Por quê: risco — a conta inteira deixa de ficar legível na memória da placa.
- Descartado: manter o token na placa sem testar (mais simples, mas expõe a conta); token só no PC pelo Lumen (contradiz D15, placa independente).
- Revisar se: o teste do relay falhar, ou a latência do relay deixar a resposta bem mais lenta que a chamada direta.
- Status: o teste falhou (V1, 2026-11-26); substituída por D41 — continua a D14.

### D23 - Sem meta de tempo, só mostrar progresso (revisa D13, 2026-11-26)
- Fato novo: no teste da V0 a placa sozinha levou 6 e 9 s; só a transcrição pelo ChatGPT levou de 2,3 a 5,5 s.
- Pergunta: que tempo de resposta é aceitável para "anota comprar leite", com e sem o PC perto.
- Decisão: sem meta de tempo fixa; a tela mostra ouvindo e pensando, e o texto da resposta aparece aos poucos.
- Por quê: escolha do usuário.
- Descartado: 3 s com o PC e até 5 s sozinha; 3 s sempre (mais trabalho e talvez inalcançável sozinha).

### D24 - Segurar para falar (revisa D7, 2026-11-26)
- Fato novo: o esp32-pager usa segurar para falar no botão lateral da mesma placa; o teste da V0 gravava 4 s fixos após o toque.
- Pergunta: como começar e terminar de falar com a placa.
- Decisão: segurar para falar — segurar o botão lateral ou o dedo na tela enquanto fala, soltar quando termina.
- Por quê: a frase não é cortada nem sobra silêncio, o que também encurta a espera.
- Descartado: tocar e a placa perceber o fim pelo silêncio (corta pausas ou espera demais com barulho); manter 4 s fixos.

### D25 - Voz do Lumen sai pela placa (detalha D17)
- Pergunta: quando o Lumen estiver perto e a resposta sair em voz (D17), de onde o som sai.
- Decisão: do alto-falante da placa; o Lumen gera a voz e manda o áudio para a placa tocar.
- Por quê: o assistente é a placa; funciona mesmo com o PC no mudo ou de fone.
- Descartado: caixas do PC (mais simples, mas a voz sai do PC); escolher no Lumen (fazer os dois caminhos).

### D26 - Pareamento da placa com o Lumen
- Pergunta: não feita
- Decisão: pareamento por código de 6 dígitos mostrado na placa e digitado no Lumen, como no esp32-pager; depois disso cada lado guarda uma chave própria.
- Por quê: detalhe técnico reversível com padrão conhecido.
- Descartado: chave digitada à mão no firmware (menuconfig), que exige recompilar.
- Decidido por: Claude, padrão (vete se errado)

### D27 - Ponte pela rede local ou pelo relay
- Pergunta: a ponte com o Lumen funciona só na mesma rede Wi-Fi ou também em redes diferentes, pelo relay.
- Decisão: tenta a rede local primeiro; se não achar o Lumen, passa pelo relay na Cloudflare, com criptografia de ponta a ponta, como no VibePulse.
- Por quê: a ponte funciona em qualquer rede.
- Descartado: só na mesma rede (mais simples, mas sem ponte em redes diferentes); decidir depois.
- Ressalva: o áudio pelo relay pode ser mais lento e ter limite de tamanho (não verificado); depende do relay da D22 existir.

### D28 - O que o painel dos agentes faz
- Pergunta: o que o painel dos agentes (Claude Code e Codex) faz na placa; o desmarcado vai para ideias guardadas.
- Decisão: avisar quando é a vez do usuário (cor e nome do projeto), mostrar a cota (limite de 5 h e semanal, e quando renova) e aprovar ações na tela.
- Por quê: escolha do usuário.
- Descartado: uso do PC (CPU, memória e GPU) — vai para ideias guardadas.

### D29 - Aprovar qualquer ação pela placa, segurando 2 s nas perigosas
- Pergunta: se um agente pedir permissão para algo perigoso (apagar uma pasta, dar push), o que a placa deixa fazer.
- Decisão: a placa aprova qualquer pedido; os perigosos pedem segurar o botão por 2 s.
- Por quê: escolha do usuário — nunca precisar ir ao PC para aprovar.
- Descartado: perigosos só aprovados no PC, como no esp32-pager (recomendação do Claude); tudo com um toque.

### D30 - Personagem é o rosto do assistente
- Pergunta: onde o personagem animado (como no bento) aparece.
- Decisão: é o rosto do assistente — ouve, pensa e fala, mexe a boca com a voz e dorme no descanso ao lado do relógio; o texto da resposta aparece embaixo.
- Por quê: dá cara à persona (D9) e mostra o progresso que a D23 pede.
- Descartado: só quando o usuário fala (descanso só com o relógio); só como mascote no descanso.

### D31 - Partes do relógio completo
- Pergunta: quais partes do relógio completo (ESP32-S3-LVGL-Clock) entram; o desmarcado vai para ideias guardadas.
- Decisão: clima (agora e amanhã, pelo open-meteo, sem chave), alarme e calendário (encaixa na V7), e configurar pelo celular (a placa cria uma rede própria e uma página para Wi-Fi, cidade e o resto).
- Por quê: escolha do usuário.
- Descartado: fotos e música pelo cartão SD — vai para ideias guardadas.
- Ressalva: configurar pelo celular é um segundo caminho além da tela de Wi-Fi da D18, que continua.

### D32 - Agenda pelo Google Agenda, via relay
- Pergunta: de onde a placa lê a agenda do dia, funcionando sem o PC (D15).
- Decisão: Google Agenda, com o acesso guardado no relay da D22; a placa lê a agenda de qualquer rede, sem o PC.
- Por quê: mantém a placa independente e sem token na memória.
- Descartado: Google Agenda pelo Lumen (sem PC não atualiza); só lembretes da própria placa (compromissos não aparecem).
- Ressalva: depende do relay da D22 existir; se o teste do relay falhar, esta decisão volta à mesa.

### D33 - Ordem depois do assistente
- Pergunta: depois do assistente de voz, em que ordem entram personagem, painel dos agentes e relógio completo.
- Decisão: personagem (junto com as telas, V1), depois painel dos agentes, por último relógio completo (clima, agenda, configurar pelo celular).
- Por quê: o personagem é o rosto do assistente (D30) e muda as telas seguintes.
- Descartado: personagem, relógio, painel (clima e agenda mais cedo); painel, personagem, relógio (telas refeitas depois).

### D34 - Testar o relay logo depois da V0
- Pergunta: não feita
- Decisão: o teste de o ChatGPT aceitar chamadas vindas da Cloudflare (D22) acontece logo depois de fechar a V0, antes da V2.
- Por quê: o resultado decide onde fica o token (D22), se a ponte usa o relay (D27) e de onde vem a agenda (D32).
- Descartado: testar só quando chegar a fase da ponte (V5), o que deixaria o token na placa por mais tempo.
- Decidido por: Claude, padrão (vete se errado)

### D35 - Relay no plano grátis da Cloudflare
- Pergunta: não feita
- Decisão: o relay usa o plano grátis do Workers, com Durable Objects em SQLite (100 mil pedidos por dia); se algum limite não bastar, o custo volta a ser pergunta ao usuário.
- Por quê: o uso de uma placa fica muito abaixo do limite diário; a resposta não muda o plano agora.
- Descartado: plano pago desde o início.
- Decidido por: Claude, padrão (vete se errado)

### D36 - Ponte direta com o celular (revisa D16, 2026-11-26)
- Fato novo: pedido do usuário depois do questionário; o Segunda Mente é um app Flutter (Dart) em playertwo1/segundamente-app.
- Pergunta: não feita — pedido direto: "crie uma ponte entre o celular e o eps32, nem que a gente precisa fazer um aplicativo para o celular tambem depois".
- Decisão: haverá ponte direta placa↔celular, mesmo que exija um aplicativo para o celular depois. O que ela faz e por onde passa ficam nas próximas perguntas.
- Por quê: palavras do usuário.
- Descartado: só pelo Lumen (D16).

### D37 - O que a ponte com o celular faz
- Pergunta: o que a ponte placa↔celular faz; o desmarcado vai para ideias guardadas.
- Decisão: tarefas nos dois sentidos com o Segunda Mente (anotadas na placa aparecem no app e vice-versa), notificações do celular na placa (ligações, WhatsApp, avisos) e configurar a placa pelo app (Wi-Fi, cidade, pareamento, personagem).
- Por quê: escolha do usuário; tarefas com o Segunda Mente é o motivo original (D2).
- Descartado: voz e IA pelo celular — vai para ideias guardadas.

### D38 - Ponte com o celular por Bluetooth LE
- Pergunta: não feita
- Decisão: a ponte com o celular usa Bluetooth LE quando o celular está perto; notificações e configuração só fazem sentido perto. Se a sincronização de tarefas longe precisar, ela passa pelo relay da V1.
- Por quê: o ESP32-S3 tem Bluetooth LE e o celular fica na mesa; não depende de estarem na mesma rede Wi-Fi.
- Descartado: só pela rede Wi-Fi (exige a mesma rede); só pelo relay (notificações atrasariam).
- Decidido por: Claude, padrão (vete se errado)

### D39 - Lado do celular dentro do Segunda Mente
- Pergunta: o lado do celular da ponte fica dentro do Segunda Mente ou num aplicativo novo só da placa.
- Decisão: dentro do Segunda Mente (playertwo1/segundamente-app, Flutter).
- Por quê: as tarefas já moram nele; um app só, sincronização direta.
- Descartado: app novo só da placa (tarefas teriam de passar entre dois apps); decidir depois.

### D40 - Ponte com o celular logo depois da ponte com o Lumen
- Pergunta: em que ponto do roadmap entra a ponte com o celular.
- Decisão: logo depois da ponte com o Lumen, antes do painel dos agentes e do relógio.
- Por quê: reaproveita o pareamento e a sincronização de tarefas da ponte com o Lumen; as tarefas com o Segunda Mente fazem parte do assistente (D2, D21).
- Descartado: logo depois das tarefas (pareamento feito duas vezes); no fim, depois do relógio.

### D41 - Token do ChatGPT continua na placa (resultado da D22, 2026-11-26)
- Fato novo: no teste da V1, o chatgpt.com respondeu HTTP 403 ("Unable to load site ... VPN") a todas as chamadas vindas do Worker da Cloudflare; direto do PC, 3/3 funcionaram. A renovação do token em auth.openai.com pelo Worker funcionou.
- Pergunta: não feita — a D22 já dizia o que fazer se o teste falhasse.
- Decisão: continua a D14 (token do ChatGPT na placa). O relay na Cloudflare segue para o que não passa pelo chatgpt.com: ponte com o Lumen em redes diferentes (D27) e agenda do Google (D32, ainda não testada pelo Worker).
- Por quê: regra da D22; contornar a proteção contra robôs do chatgpt.com não é uma opção.
- Descartado: insistir no relay para o ChatGPT; mover o token para o PC (contradiz D15).
- Decidido por: Claude, padrão (vete se errado)

## Suposições (confirmar)
- O usuário usa o Google Agenda como calendário — se estiver errado: muda a fonte da agenda na D32.

## Decidir vendo
- Aparência do personagem (D30): portar os quatro personagens do bento para a placa e mostrar animando no fundo preto — aprovado quando: o usuário escolhe um dos quatro ou pede um próprio no estilo Segunda Mente.

## Riscos
- Bluetooth LE e Wi-Fi ao mesmo tempo consomem memória interna, que já faltou para a tela no teste da V0 (D38) — sinal de alerta: mais falhas ESP_ERR_NO_MEM com o Bluetooth ligado.
- O backend do ChatGPT bloquear ou limitar chamadas vindas da Cloudflare, ou mudar os endpoints não oficiais (D14, D22) — sinal de alerta: erro 403 ou desafio de bot no teste do relay (D34).
- O relay passa a guardar as chaves do ChatGPT e do Google (D22, D32): se a conta da Cloudflare vazar, as duas vazam — sinal de alerta: acesso estranho no painel da Cloudflare.
- Um comando destrutivo (apagar pasta, push, publicar) aprovado de longe pela placa, sem ver o contexto no PC (D29) — sinal de alerta: aprovação na placa de pedido que o usuário não reconhece; a tela precisa mostrar o comando inteiro antes de aceitar os 2 s.

## Ideias guardadas
- Uso do PC (CPU, memória e GPU) na placa, do esp32-pager (D28).
- Fotos e música pelo cartão SD, do ESP32-S3-LVGL-Clock (D31).
- Voz e IA pelo celular quando o PC não está perto (D37).

## Próximos passos
- Roadmap revisado em [docs/roadmap/ASSISTENTE-DE-VOZ.md](../roadmap/ASSISTENTE-DE-VOZ.md): entraram V1 Relay, V7 Ponte com o celular, V8 Painel dos agentes (a cota vem da etapa Painel de uso) e V9 Relógio; telas e personagem viraram V2.
- Fechar a V0: corrigir as falhas de desenho da tela (V0.7) e repetir o teste de 3 perguntas.
- Depois do CP0, testar o relay (V1, D34).

## Em aberto
- De onde ler a cota do Claude Code e do Codex (D28) · bloqueia: não · decidir quando: na fase do painel dos agentes · depende de: Claude (verificar as fontes que o VibePulse usa)
- Como o Lumen recebe o aviso de "sua vez" e os pedidos de permissão dos agentes (hooks do Claude Code, plugin do Codex) · bloqueia: não · decidir quando: na fase do painel dos agentes · depende de: Claude (técnico)
- Defeito da tela sem memória durante as chamadas de rede (ESP_ERR_NO_MEM) · bloqueia: não · decidir quando: na correção da V0 · depende de: Claude (técnico)
