# Assistente de voz da placa
Status: concluído · Início: 2026-11-26 · Sessões: 2026-11-26
Objetivo: a placa ouve uma pergunta ou pedido do usuário, responde em voz alta e mostra algo na tela. Uso principal: na mesa do usuário.
Por quê: "quero o assistente de voz" (escolhido antes do cartão SD).
Sucesso: o usuário fala "anota comprar leite" e a placa responde em até 3 segundos (D13).
Fora de escopo: palavra de ativação (só toque na tela por enquanto). Todo o resto citado entra (D12).
Combinado: tamanho estimado 10 a 15 perguntas · ritmo normal · nenhuma delegação ainda.

## Contexto
- Placa fica na mesa do usuário, provavelmente com alimentação por USB (a confirmar) — fonte: resposta do usuário
- Cartão SD não é descartado: o usuário quer implementá-lo depois, como segunda funcionalidade — fonte: resposta do usuário
- "Igual o aplicativo" = Segunda Mente (https://github.com/playertwo1/segundamente-app, público, Flutter/Android): diário local-first com tarefas (subtarefas, prioridades, lembretes), chat, personas, transcrição Whisper no aparelho e provedores de IA configuráveis (OpenAI, Gemini, Claude, Bedrock, OpenRouter, Ollama) — fonte: README do repo
- Padrão visto em projetos de ESP32 com IA de voz: a placa manda áudio por WebSocket a um servidor intermediário, que guarda a chave e fala com o serviço de IA — fonte: [AssemblyAI](https://assemblyai.com/docs/getting-started/end-to-end-examples/realtime-esp32), [ElatoAI/OpenAI cookbook](https://developers.openai.com/cookbook/examples/voice_solutions/running_realtime_api_speech_on_esp32_arduino_edge_runtime_elatoai) (pesquisa web, não testado aqui)
- Preço do OpenAI Realtime (voz para voz): cerca de US$ 0,10 por minuto de conversa, estimativa minha a partir de tokens de áudio de terceiros; NÃO verificado na página oficial de preços — fonte: [OpenAI custos](https://developers.openai.com/api/docs/guides/realtime-costs)
- Gemini Live API: preços listados de forma conflitante em cópias da página (áudio entrada US$ 2,10–3,00 e saída US$ 8,50–12,00 por 1M tokens; um nível gratuito com limites baixos). NÃO verificado na página oficial; português e uso por WebSocket não confirmados — fonte: [ai.google.dev/pricing](https://ai.google.dev/gemini-api/docs/pricing)
- gpt-realtime-mini: áudio US$ 10 entrada / US$ 20 saída por 1M tokens (visto só em agregadores e na página do 2.1 mini); português não confirmado; um blog cita desligamento do gpt-realtime-mini em 2027-01-20 — fonte: [OpenAI](https://developers.openai.com/api/docs/models/gpt-realtime-2.1-mini) (não verificado)
- Palavra de ativação roda na própria placa com ESP-SR/WakeNet ou microWakeWord — fonte: pesquisa web, não verificado se serve para português do Brasil
- Firmware atual grava e toca áudio de 3 s, 22050 Hz, mono, 16 bits, gravação em PSRAM — fonte: firmware/main/audio.c
- Firmware usa 1 dos 3 microfones ES7210 — fonte: sessão anterior (não reverificado)
- A flash de 16 MB pode ser lida por quem tiver a placa; chave de API no firmware fica exposta — fonte: backup da flash (sessão anterior)

## Decisões
### D1 - Objetivo do assistente
- Pergunta: "por que você escolheu o assistente de voz em vez do cartão SD, onde a placa vai ficar e o que imagina pedindo para ela?"
- Decisão: assistente de voz é a primeira funcionalidade; a placa fica na mesa do usuário; cartão SD virá depois.
- Por quê: "quero o assistente de voz"; o cartão SD "ainda vou colocar nele".
- Descartado: cartão SD agora (fica para depois, não foi descartado).

### D2 - Pedidos que a placa deve atender
- Pergunta: "o que você imagina pedindo para ela?" (exemplos reais)
- Decisão: três pedidos — perguntar a hora; conversar com a IA; anotar tarefas. Um quarto pedido ("igual trabalha o aplicativo", segundo o usuário) ainda não está claro.
- Por quê: resposta do usuário, palavras dele.
- Descartado: nada ainda.

### D3 - Relação com o app Segunda Mente
- Pergunta: "a placa deve funcionar sozinha, só copiando o jeito do app, ou ficar ligada ao app?"
- Decisão: sozinha, copiando o jeito do app (tarefas e chat com a IA). Sem sincronização.
- Por quê: recomendação aceita: mais simples e funciona já; app guarda tudo no celular e não mostrou porta para outros aparelhos (não verificado a fundo).
- Descartado: ligada ao app (exige mudar o app ou criar servidor); "sozinha agora, ligar depois".

### D4 - Onde roda a IA
- Pergunta: "a placa deve falar direto com o serviço de IA, ou passar por um programa seu no PC/servidor que guarda a chave?"
- Decisão: a placa fala direto com o serviço de IA pela internet (Wi-Fi), sem programa intermediário.
- Por quê: escolha do usuário; não deu motivo, só escolheu "Direto da placa ao serviço".
- Descartado: programa intermediário no PC (recomendado por mim: chave segura, mas PC ligado); servidor na nuvem (custo e manutenção).
- Ressalva: escolha do usuário apesar de a chave ficar legível na flash da placa; confirmou mantendo, com chave só para a placa e limite de gasto.
- Mão única: não é de dados, mas a chave gravada já deve ser considerada exposta.
- Revisar se: a placa sair da mesa dele, outra pessoa ter acesso físico à placa, ou houver cobrança inesperada.

### D5 - Proteção da chave de API
- Pergunta: "mantém direto, com chave só para a placa e limite de gasto?"
- Decisão: chave exclusiva da placa, com limite de gasto no serviço de IA, revogável e trocável por regravação do firmware. A chave não vai para o git (fica em sdkconfig/menuconfig, como o Wi-Fi).
- Por quê: consequência de D4; o usuário aceitou o risco com o limite.
- Descartado: chave no PC (D4); nenhuma proteção.
- Decidido por: Claude, padrão (vete se errado) para o detalhe de guardar fora do git, que segue o que já se faz com o Wi-Fi.

### D6 - Tipo de voz
- Pergunta: "modelo único de voz (voz para voz) ou três etapas separadas (fala→texto, IA, texto→fala)?"
- Decisão: modelo único de voz. O serviço específico (OpenAI Realtime, Gemini Live ou outro) ainda será escolhido.
- Por quê: recomendação aceita: respostas mais rápidas, menos código na placa.
- Descartado: três etapas separadas (mais demora e três serviços para configurar); custo por minuto maior aceito.
- Revisar se: a conta mensal passar do que o usuário aceita.

### D7 - Gatilho
- Pergunta: "tocar na tela ou palavra de ativação?"
- Decisão: tocar na tela para chamar o assistente.
- Por quê: recomendação aceita: placa na mesa, só gasta depois do toque.
- Descartado: palavra de ativação (placa sempre ouvindo, modelo em português não verificado); pode voltar como fase depois.

### D8 - Idioma
- Pergunta: não feita
- Decisão: português do Brasil na conversa, na voz e na tela.
- Por quê: o usuário fala português do Brasil; é o padrão provável.
- Descartado: nenhuma alternativa sensata.
- Decidido por: Claude, padrão (vete se errado)

### D9 - Personalidade
- Pergunta: "como você quer que o assistente fale e se comporte: tom, tamanho das respostas, e se lembra de conversas anteriores?"
- Decisão: inspirada nas personas da Segunda Mente (personagem com nome e jeito próprio). Detalhes do tom ficam comigo: simpático e direto, respostas faladas curtas (1 a 3 frases, no máximo 6 quando o assunto pede, como o app orienta), sem enrolação.
- Por quê: "se inspire nas personas do segundamente".
- Descartado: nada dito.
- Decidido por: Claude, delegado (tom e tamanho); o nome do personagem fica para a implementação, se o usuário não escolher.

### D10 - Memória das conversas
- Pergunta: mesma de D9 (parte "lembrar")
- Decisão: o assistente tem que lembrar das conversas anteriores, mesmo depois de reiniciar a placa.
- Por quê: "tem que lembrar das conversas anteriores".
- Descartado: começar do zero a cada vez.
- Decidido por: o usuário; como guardar (resumos curtos na flash da placa, enviados como contexto no início de cada conversa) é padrão técnico meu — Claude, padrão (vete se errado). Sem PC no meio (D4), a memória mora na placa; a flash é lida por quem tiver a placa, então a memória também fica exposta.

### D11 - O que mostrar na tela
- Pergunta: "o que deve aparecer na tela enquanto usa o assistente?" (marcar vários)
- Decisão: os quatro itens: estado (ouvindo, pensando, falando), texto da resposta, lista de tarefas, e hora e bateria como hoje (tela de descanso).
- Por quê: marcou todas as opções.
- Descartado: nada.

### D12 - Fora de escopo
- Pergunta: "o que fica de fora da primeira versão?" (marcar vários); depois confirmada com a consequência.
- Decisão: só a palavra de ativação fica de fora. Entram na primeira versão: cartão SD, lembretes com aviso na hora, e os extras (controle de casa, música, pesquisa na web, vários personagens).
- Por quê: marcou só a palavra de ativação e confirmou "sim, tudo isso entra agora".
- Descartado: cortar SD, lembretes e extras para fases seguintes (recomendado por mim).
- Ressalva: escolha do usuário apesar de a primeira versão virar vários projetos em um, com prazo bem maior; contradiz o "cartão SD vem depois" de D1, que passa a valer só como ordem de trabalho dentro do escopo.

### D13 - Como saber que deu certo
- Pergunta: "como você vai saber que deu certo? exemplo concreto do que a placa faz na mesa"
- Decisão: dizer "anota comprar leite" e a placa responder em até 3 segundos; a tarefa aparece na lista.
- Por quê: palavras do usuário.
- Descartado: nada.

## Suposições (confirmar)
- Alimentação por USB na mesa — se estiver errado (bateria), muda a prioridade de consumo e o modo de espera.
- Os 3 segundos contam do fim da fala até a placa começar a responder (voz ou texto) — se for até a resposta terminar, o limite fica bem mais apertado.
- "A tarefa aparece na lista" faz parte de "deu certo" — se não, só a resposta conta.

## Decidir vendo
- (vazio)

## Riscos
- Chave de API gravada no firmware pode ser lida por quem tiver a placa — sinal de alerta: chave aparecer no código ou no binário.

- Primeira versão grande demais (D12) — sinal de alerta: o assistente básico (voz, tarefas, memória) ainda não funcionar quando os extras começarem.
- Meta de 3 segundos (D13) com Wi-Fi e IA remota pode falhar em horário de rede ruim — sinal de alerta: medir o tempo na primeira conversa de teste.
- Custo mensal do serviço de voz não estimado e sem teto definido além do limite da chave (D5) — sinal de alerta: cobrança acima do esperado.

## Em aberto
- Relação com o app Segunda Mente (independente, só copiar o jeito, ou sincronizar) · bloqueia: sim · decidir quando: próxima pergunta · depende de: usuário
- Anotar tarefas: onde ficam guardadas (na placa ou no PC) e como se marcam como feitas · bloqueia: sim · depende de: usuário
- Onde roda a IA (direto no serviço ou por servidor no PC) · bloqueia: sim
- Proteção da chave de API · bloqueia: sim
- Qual serviço de voz específico (OpenAI, Gemini, outro): custo, português e limites a verificar nas páginas oficiais · bloqueia: sim
- Extras de D12 estão vagos: qual controle de casa (que aparelhos), qual música (serviço), pesquisa na web (como) e como trocar de personagem · bloqueia: sim · decidir quando: antes do roadmap · depende de: usuário
- Cartão SD: para que serve no assistente (guardar memória, áudios, outra coisa) · bloqueia: não
- Idioma (pt-BR provável) · bloqueia: não
- O que mostrar na tela · bloqueia: não

## Próximos passos
- Usuário confirmou: implementar numa sessão nova (nenhum código nesta).
- Na sessão nova: ler este arquivo, verificar nas páginas oficiais preço, português e limites do serviço de voz (OpenAI Realtime e Gemini Live) e escolher um; resolver os extras vagos (Em aberto) antes de planejar; sugerir fases (assistente básico primeiro).
- Criar a chave de API exclusiva da placa com limite de gasto e guardá-la só em firmware/sdkconfig.
