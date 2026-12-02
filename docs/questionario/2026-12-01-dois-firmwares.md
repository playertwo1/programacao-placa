# Dois firmwares na mesma placa
Status: concluído (D1–D12) · Início: 2026-12-01 · Roadmap: [DOIS-FIRMWARES](../roadmap/DOIS-FIRMWARES.md)
Objetivo: Trabalho (Orbit) e Programação (Agent Habitat) na mesma placa, troca por Configurações.
Combinado: Orbit primeiro, depois Habitat (Rafael, 01/12/2026).

## Contexto
- O [Plano v0.1](../roadmap/dois-firmwares/PLANO-v0.1.md) fala em "Lumen LAN", mas a etapa [MQTT](../roadmap/MQTT.md) diz que o MQTT substitui o pareamento e a sincronização pela rede local. Os dois precisam concordar — fonte: os dois documentos.
- O Orbit já tem `/api/today`, avisos só com tipo (D68) e contagens do radar — fonte: `orbit-pj` `935689d`.
- O Habitat expõe `/habitat/snapshot` nas portas 23433–23437 — fonte: `agent-habitat/src`.
- Sprites de Clawd e Cloudling não estão sob a licença do código do Habitat — fonte: `agent-habitat/NOTICE.md`.
- O firmware atual mede cerca de 1,85 MiB; não medido com voz, harness e as telas novas — fonte: Plano v0.1.

## Perguntas
| # | Pergunta | Por que importa | Resposta |
|---|---|---|---|
| Q1 | Por onde o dado chega à placa: MQTT (como a etapa MQTT), HTTP na rede local pelo Lumen, ou os dois? | Resolve o conflito Plano v0.1 × MQTT | MQTT + HTTP local |
| Q2 | Quem busca o resumo do Orbit: o Lumen (a placa só fala com o Lumen) ou a placa direto no Orbit? | Define se o Orbit precisa de credencial de dispositivo (O2) | Placa direto no Orbit |
| Q3 | Antes do dual boot, aceita um período com o firmware Trabalho como build único (gravado pela USB), para validar as telas do Orbit primeiro? | Permite começar pelo Orbit sem esperar F2–F4 | Sim, telas primeiro |
| Q4 | Tarefas no Trabalho: continuam vindo do Segunda Mente, passam a ser o Meu Dia do Orbit, ou ficam separadas? | O5 e o formato da C2 do Orbit | Meu Dia do Orbit |
| Q5 | Estado dos agentes: o Lumen lê o snapshot do Habitat, ou o Lumen segue como coletor e o Habitat fica só como referência? | Evita coleta duplicada (H1) | Placa lê o Habitat direto |
| Q6 | Arte dos moradores: pixel art nova feita pelos agentes, desenho seu, ou formas simples por enquanto? | H2 | Manter as artes atuais |
| Q7 | O assistente de voz (Segunda Mente) fica nos dois firmwares, só no Programação, ou some do Trabalho? | Tamanho do slot de 4 MiB e escopo do Trabalho | Em nenhum: só visualizar e acompanhar |
| Q8 | Antigravity entra como terceiro morador já no MVP? O Lumen já lê o estado dele? | H1/H2 | Sim, os três já |
| Q9 | Existe placa reserva para a bancada (F3/F4)? | Sem ela, a restauração é provada na placa de uso, com autorização | Não, só a de uso |
| Q10 | Qual firmware sobe por padrão depois de uma recuperação USB? | F4 | O último que funcionou |
| Q11 | Bloqueio de troca por alarme iminente: 2 minutos está bom? | F4.2 | 2 minutos |
| Q12 | No Trabalho, tocar um som quando surgir conversa sem resposta, ou só mostrar? | O4 | Bipe curto |

## Decisões
### D1 - Transporte (Q1)
- Decisão: MQTT para estados (agentes, avisos) e HTTP na rede local para o resumo do Orbit e o que for grande.
### D2 - Orbit → placa (Q2)
- Decisão: a placa chama o Orbit direto na rede local. Exige credencial de dispositivo só leitura no Orbit (O2), com decisão registrada lá.
### D3 - Ordem (Q3)
- Decisão: firmware Trabalho primeiro como build único gravado pela USB; dual boot (F2–F4) depois de validar as telas.
### D4 - Tarefas do Trabalho (Q4)
- Decisão: vêm do Meu Dia do Orbit. Depende da C2 do Orbit; até lá, Tarefas do Trabalho usa fixture.
### D5 - Coleta dos agentes (Q5)
- Decisão: a placa lê o Habitat direto pela rede local. O servidor do Habitat hoje só escuta em `127.0.0.1` (`src/server.js:1509`) e tem rotas que aprovam ações (`/habitat/permission`). Precisa de um acesso novo no Habitat, só leitura do snapshot, com credencial e sem as rotas de aprovação (H1).
### D6 - Arte (Q6)
- Decisão: manter as artes atuais dos moradores (temas do Habitat). Uso pessoal na própria placa; rever o `NOTICE.md` do Habitat se o repositório do Bento ficar público ou a arte for distribuída.
### D7 - Voz (Q7)
- Decisão: nenhum dos dois firmwares tem assistente de voz por enquanto; os dois são para visualizar e acompanhar. O código de voz sai dos dois alvos (fica no histórico do git).
### D8 - Bancada (Q9)
- Decisão: não há placa reserva. F3 e F4 rodam na placa de uso, cada gravação com autorização específica de Rafael registrada em F-FUNDACAO.
### D9 - Antigravity (Q8)
- Decisão: Claude, Codex e Antigravity entram juntos no MVP; as 8 cenas desde o início.
### D10 - Firmware padrão (Q10)
- Decisão: depois de recuperação ou troca que falhou, sobe a última imagem confirmada.
### D11 - Bloqueio por alarme (Q11)
- Decisão: troca bloqueada se houver alarme nos próximos 2 minutos.
### D12 - Aviso no Trabalho (Q12)
- Decisão: bipe curto quando a contagem de conversas sem resposta ou de follow-ups vencidos aumentar. Só bipe, sem voz (D7).
