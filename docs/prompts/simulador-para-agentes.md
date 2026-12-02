# Prompt: como usar o simulador do firmware (para outro agente)

Cole o bloco abaixo numa sessão aberta em `C:\Users\notefael\projetos\esp32-s3-amoled-2-16`.

````text
Você vai testar telas do firmware da placa ESP32-S3 AMOLED 2.16" (480x480) usando o SIMULADOR, sem a placa. Ele roda o código real do firmware (LVGL 9 + as telas de verdade) numa janela SDL no PC. Responda em português. Não grave nada na placa e não mexa na COM7.

## Onde fica
tools/simulador (leia README.md e CMakeLists.txt). Fontes do firmware: firmware/main (produto) e firmware/components/bento_core (núcleo). O simulador só substitui hardware, rede e FreeRTOS (src/sim_stubs.c, sim_rtos.c, sim_fixtures.c).

## Compilar e abrir (PowerShell, dentro de tools/simulador)
  .\compilar.ps1                        # firmware completo, build em build\
  .\compilar.ps1 -Produto trabalho      # main.c como o alvo Trabalho (abre direto na tela Trabalho), build em build-trabalho\
  .\executar.ps1 [-Produto trabalho]
Precisa do MSYS2 UCRT64 em C:\msys64 (já instalado). Para rodar o .exe direto no bash: export PATH="/c/msys64/ucrt64/bin:$PATH".

## Dirigir sem mexer no mouse (o jeito para agentes)
O simulador lê COMANDOS DA ENTRADA PADRÃO, uma linha cada. Exemplo:
  printf 'esperar 1500\ntecla w\nesperar 500\nsnap capturas/x.bmp\nsair\n' | ./build/simulador.exe
Comandos: `esperar MS` · `tecla X` · `snap arq.bmp` (captura 480x480, converta com PIL: Image.open(...).convert('RGB').save('x.png') e abra a imagem) · `botao boot|lateral` (aperta 100 ms; dê `esperar 300` entre apertos, senão eles se fundem) · `alarme HH MM rótulo` · `orbit_concluir N` · `ui_teste N` · `orbit_teste` e `habitat_teste` (validam leitores contra as fixtures; devem terminar em "tudo certo") · `habitat NOME` (injeta tools/fixtures/habitat_summary/NOME.json) · `casa` (abre/fecha a Casa Viva) · `sair`.
Sempre dê `esperar 1500` no começo (o boot leva um instante) e termine com `sair`.
NÃO funciona: `toque X Y` (cliques injetados não chegam ao LVGL). Para abrir detalhes use `ui_teste` ou teclas.

## Teclas (também valem em `tecla X`)
D descanso · U uso · G agentes · T tarefas · L alarmes · C agenda · S ajustes · W abre/fecha a tela Trabalho · O troca a fixture do resumo do Orbit · ←/→ página do Trabalho · V/B = botões BOOT/lateral (no Trabalho: lateral avança, BOOT volta) · A alterna 0–3 agentes trabalhando · N pedido do agente (NEEDS YOU) · H histórico · K liga/desliga o "PC de mentira" (Lumen) · P notificação · 0–6 rostos.

## Dados de teste
- tools/fixtures/orbit_summary/*.json e orbit_tasks/*.json (contratos orbit.summary e orbit.tasks v1), habitat_summary/*.json (habitat.summary v1). As pastas invalidos/ devem ser RECUSADAS pelo leitor.
- Dados persistidos do simulador ficam em tools/simulador/sim-data/ (apague a pasta para recomeçar).
- Orbit REAL no simulador: defina ORBIT_SIM_URL (ex.: http://127.0.0.1:8090) e ORBIT_SIM_KEY (token orbd_...) antes de abrir; as rotas /api/device/* passam por curl. Sem isso usa as fixtures. Nunca coloque o token em arquivo, log ou commit.

- Trabalho (D73): `orbit_msg NOME` (fixture de orbit_message), `orbit_tarefas NOME` (v2), `rolar N` (rola a lista em px), `orbit_falha_envio 0|1|2` (0 enviado, 1 não enviado, 2 incerto; o Orbit falso só aceita o envio com o `sha` do texto mostrado), `sha_teste`, `orbit_falha_geracao 0|1`, `ui_teste 2..6` (detalhe da mensagem, Gerar resposta, pedir confirmação, Enviar, Cancelar; antes, `tecla Right` abre a página Mensagens). Capturas do envio D74 em `tools/simulador/capturas/d74/`. A resposta pela placa usa um Orbit falso (`http://orbit-sim`); nenhum envio real. toque real e deslize vertical continuam NOT_RUN.

## Regras
- Fixtures e capturas só com dados sintéticos (D73 permite nome/texto na tela da placa, mas nunca de cliente real em fixture, log ou captura).
- Bug que só aparece no simulador pode ser do simulador: confirme com o build do ESP-IDF antes de mexer no firmware (`idf.py -B build/trabalho build`, em firmware/, depois de `. $HOME\esp\esp-idf-v6.1.1\export.ps1`).
- Ao editar C por script, cuidado com "\n": em heredoc ele vira quebra real. Use a ferramenta de edição de arquivos.
- Mostre a captura (.png) como evidência do que testou; teste não executado é NOT_RUN.
- Commits só dos arquivos da sua tarefa, em português, na main; push só se eu pedir.
````
