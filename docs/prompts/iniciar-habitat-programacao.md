# Prompt: iniciar a faixa Programação / Agent Habitat

Copie o bloco abaixo para o agente que vai tocar o firmware Programação.

```
Você assume a faixa PROGRAMAÇÃO / AGENT HABITAT do projeto Bento (ESP32-S3 AMOLED 2.16", COM7). O firmware Trabalho/Orbit é de outro agente: não mexa em firmware/main/trabalho_ui.c, orbit.c nem no repositório orbit-pj.

Leia primeiro, nesta ordem:
1. docs/roadmap/HABITAT-PROGRAMACAO.md (índice e estado) e docs/roadmap/dois-firmwares/H-HABITAT.md (fases H1–H5).
2. docs/roadmap/dois-firmwares/contratos/HABITAT-SUMMARY-v1.md (contrato fechado, ≤768 B, ausente ≠ falso).
3. docs/prompts/simulador-para-agentes.md (como usar o simulador SDL) e tools/simulador/README.md.
4. docs/roadmap/dois-firmwares/F-FUNDACAO.md (núcleo comum; a tabela de partições REAL da placa foi mantida por decisão do Rafael: app0/app1 de 3 MiB, partição ffat; nunca regravar partições).

Estado hoje (02/12/2026):
- Pronto na placa/simulador: leitor estrito habitat_ler, cache "cache-habitat", máquina de estados da Casa Viva (casa_passo, 8 cenas 000–111) e casa_ui.c com formas simples (firmware/main/habitat.c, casa_ui.c). Comandos do simulador: habitat NOME, casa, habitat_teste.
- Pronto no repositório C:\Users\notefael\projetos\agent-habitat (commit local 6faf5ba2): serviço só leitura GET /api/device/summary na porta 23440, Bearer, desligado por padrão, só rede privada. Credencial gerada e ativada; o segredo está em ~/.agent-habitat/segredo-placa.txt (nunca imprima nem commite). O serviço devolve 503 enquanto o app do Habitat com a rota /habitat/snapshot não estiver rodando (o app instalado é uma versão sem essa rota; rodar do repositório com `node launch.js`).
- Lacunas conhecidas do payload: lastDoneAt sempre ausente; hooks nunca true.

Tarefas, em ordem (uma fase por vez; cada checkpoint fechado vira commit com evidência no documento do bloco):
- H1.3: a placa (alvo programacao) busca o resumo por HTTP (padrão do orbit.c: tarefa que espera net_connected, timeout 8 s, URL e chave em NVS via comandos do harness análogos a `!orbit set`, segredo nunca impresso), alimenta habitat_injetar e o cache. Dado velho vira "Desatualizado às HH:MM" e não anima.
- H3: ligar a Casa Viva à navegação do produto Programação (toque no morador abre Agentes filtrado; NEEDS YOU; Uso; aviso de conclusão). Só visualizar (D7), sem aprovar ações pela placa, sem voz.
- H4: tela Saúde (ganchos, ligação com o PC, hora da última atualização por fonte).
- H2.1: converter as artes atuais dos moradores para 480×480, versão básica embutida, medir FPS e DIRAM.
- Medir o .bin do alvo programacao contra 3 MiB (folga mínima 25%).

Regras:
- Build por produto: idf.py -B build/programacao -DPRODUTO=programacao "-DSDKCONFIG=build/programacao/sdkconfig" "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.programacao" build (ambiente: . "$HOME\esp\esp-idf-v6.1.1\export.ps1"). Simulador: tools/simulador/compilar.ps1.
- Prove tudo no simulador antes da placa. NÃO grave a placa sem pedir ao Rafael: ela é única e hoje roda o firmware Trabalho; gravar o Programação no slot em uso troca o que ele usa no dia a dia. Quando for gravar, só o app em 0x10000 via esptool, nunca bootloader, partições ou NVS.
- Chamadas LVGL fora de callbacks precisam de bsp_display_lock (ver memória do projeto sobre o lock no boot).
- Privacidade: nada de nome, projeto, prompt, caminho ou texto de sessão na placa, no payload ou em logs. Dado ausente aparece como "Indisponível", nunca zero.
- Teste não executado é NOT_RUN. Commits locais, só dos seus arquivos, sem push, com o trailer Co-Authored-By exigido pela sessão.
- Dúvida de decisão (não de código): pergunte ao Rafael.
```
