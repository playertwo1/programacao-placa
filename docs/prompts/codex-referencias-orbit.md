# Prompt para o Codex: referências visuais do firmware Trabalho (Orbit)

Cole o bloco abaixo no Codex, com a pasta `C:\Users\notefael\projetos\esp32-s3-amoled-2-16` aberta. Ele substitui a seção "Trabalho (Orbit)" do [prompt anterior](codex-referencias-faltantes.md). O levantamento das telas está em [orbit-telas.md](../roadmap/dois-firmwares/orbit-telas.md).

```text
Crie as imagens de referência visual das telas do firmware "Trabalho" da placa Waveshare ESP32-S3-Touch-AMOLED-2.16. Esse firmware mostra o Orbit PJ (CRM do Rafael) num visor de mesa. Fale comigo em português do Brasil.

## Formato (vale para todas)
- PNG 480×480, tela QUADRADA (nunca redonda), fundo preto AMOLED, sem moldura de aparelho.
- Texto em português do Brasil, legível a 480 px; alvos de toque com pelo menos 48 px; use a fonte Inter já usada nas telas existentes.
- Siga o estilo já aprovado: veja `docs/design/referencias/README.md`, `docs/design/referencias/refinamento/README.md`, `uso-3-provedores-480.png` e `configuracoes-480.png`. As 5 telas do Início do Trabalho que já rodam no simulador estão em `docs/design/referencias/trabalho/simulador/`; use-as como base de layout e cores (cartões escuros #1C1B19, texto marfim #F3EEE6, apoio #AAA6A0, âmbar #E99A3D, vermelho #FA494F, azul #8FB0E8 para "observar"). Pode melhorar, mas mantenha a linguagem.
- NÃO redesenhe o personagem Bento. Esta placa não tem voz: nada de microfone, "falar" ou "perguntar".
- A tela só mostra e acompanha. Nada de botão que envie mensagem ou responda cliente. Onde houver ação, é só concluir, adiar e abrir no notebook.
- Dado ausente aparece como "—" ou "Indisponível" (nunca como zero). Dado velho mostra "Desatualizado às HH:MM" em âmbar e valores esmaecidos.
- Use só dados fictícios ("Cliente Exemplo", "Empresa Exemplo"). Nenhum nome, telefone ou valor real.

## Entregas (salve em `docs/design/referencias/trabalho/`, uma subpasta por grupo)

### 1. Início (pasta `inicio/`)
Refine as 5 telas do simulador e acrescente: `inicio-desatualizado-480.png` (dados esmaecidos, cabeçalho âmbar) e `inicio-carregando-480.png`.

### 2. Mensagens (pasta `mensagens/`)  ← pedido do Rafael
Em duas variantes, porque o texto da mensagem hoje NÃO passa para a placa (decisão de privacidade pendente). Nomeie com o sufixo da variante.
- Variante v1 (só contagem, sem nome nem texto): `mensagens-lista-v1-480.png` (contagem "sem resposta" e "rascunhos aguardando", e linhas genéricas "Conversa · aguardando há 12 min", "Conversa · aguardando há 2 h", mais antigas primeiro), `mensagens-vazia-480.png` ("Nenhuma conversa esperando"), `mensagens-indisponivel-480.png`, `aviso-mensagem-v1-480.png` (aviso curto que surge sobre qualquer tela: "Nova mensagem · 4 sem resposta", some sozinho).
- Variante v2 (com nome do contato e prévia curta do texto, exigiria contrato novo): `mensagens-lista-v2-480.png` (nome, prévia de uma linha, há quanto tempo, contador por conversa), `mensagem-detalhe-v2-480.png` (texto completo rolável, somente leitura, rodapé "Responder no notebook", sem campo de digitar), `aviso-mensagem-v2-480.png` (nome e prévia).

### 3. Meu Dia — a lista de tarefas (pasta `meu-dia/`)  ← pedido do Rafael
É a tela Tarefas do firmware Trabalho (o Meu Dia do Orbit, estilo Microsoft To Do). Tarefas sem cliente, com ordem manual, horário de alarme opcional e adiar.
- `meu-dia-lista-480.png`: contador "feitas 3 de 7"; atrasadas em vermelho no topo; depois as de hoje na ordem do Rafael, algumas com horário e sininho de alarme; concluídas de hoje riscadas no fim; círculo de marcar com 48 px de toque.
- `meu-dia-vazio-480.png` ("Tudo feito por hoje"), `meu-dia-longa-480.png` (lista maior com indicação de rolagem), `meu-dia-indisponivel-480.png` (Orbit offline: mostra a última lista como "Desatualizado às HH:MM").
- `meu-dia-item-480.png` (detalhe: título, horário, alarme, botões Concluir e Adiar), `meu-dia-adiar-480.png` (opções: +10 min, hoje à tarde, amanhã, escolher dia), `meu-dia-alarme-tocando-480.png` (alarme da tarefa: Concluir e Adiar 10 min).
- Opcional: `meu-dia-nova-tarefa-480.png` (criação rápida com teclado na tela).

### 4. Follow-ups e Agenda (pasta `agenda/`)
- `followups-hoje-480.png`: próximos retornos de hoje por horário, com rótulo genérico "Follow-up" (SEM nome de cliente), faixa "Atrasados (2)" em vermelho, e itens sem horário agrupados.
- `agenda-hoje-480.png`: compromissos de hoje por hora, o próximo em destaque, rótulo genérico "Compromisso" (sem título).
- `agenda-semana-480.png`: visão compacta da semana, um bloco por dia com pontos de quantidade.

### 5. Radar, Pipeline e Metas (pasta `painel/`)
- `radar-480.png`: carteira em crítico (vermelho), atenção (âmbar) e observar (azul), com contagens grandes e uma barra proporcional; sem nomes.
- `pipeline-480.png`: contagem por etapa (Novo lead, Qualificado, Proposta, Negociação, Ganho), como funil ou barras; sem nomes e sem valores em reais.
- `metas-480.png`: progresso da meta do período em porcentagem, dias restantes e ritmo ("no ritmo" / "atrasada 12%"); sem valores em reais.

### 6. Envios, Saúde e Avisos (pasta `sistema/`)
- `envios-480.png`: envios agendados hoje e falhas; `envios-falhou-480.png`.
- `saude-orbit-480.png`: automações (ok/falharam), envios agendados (ok/falharam), ligação com o notebook, hora da última leitura; `saude-sem-ligacao-480.png`.
- `avisos-480.png`: central de avisos por tipo (conversa sem resposta, rascunho aguardando, follow-up vencido, automação falhou, envio agendado falhou), cada um com contagem e hora do último.
- `resumo-semana-480.png` (opcional): contagens da semana (conversas respondidas, follow-ups concluídos).

### 7. Navegação (pasta `navegacao/`)
- `faixa-trabalho-480.png`: proponha a faixa horizontal do Trabalho com 6 páginas: Início · Mensagens · Meu Dia · Agenda · Alarmes · Mais, com os pontos de página como nas telas existentes (veja `docs/design/referencias/v2/README.md`).
- `mais-grade-480.png`: a página "Mais" como grade de atalhos (Radar, Pipeline, Metas, Envios, Saúde, Avisos, Configurações), toque ≥ 48 px.

## Fora (não desenhe)
Clientes, Empresas (360), Orbit IA (chat), Salas, Login, Ajuda e configurações de IA: têm dado de cliente, texto livre ou digitação longa.

## Regras
- Não altere imagem existente. Não mexa em `firmware/` nem em `tools/`.
- Crie `docs/design/referencias/trabalho/README.md` com o índice: o que cada imagem mostra, de qual página do Orbit vem e se é variante v1 ou v2.
- Ao final, liste o que criou, o que ficou de fora e qualquer dúvida de design. Não faça commit nem push.
```
