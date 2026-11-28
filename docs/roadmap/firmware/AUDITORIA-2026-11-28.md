# Auditoria do firmware: 28/11/2026

**Ponto de recuperação:** tag `pre-auditoria-2026-11-28` (commit `0e3e731`). Para voltar: `git checkout pre-auditoria-2026-11-28 -- firmware`.

**Método:** cinco auditores independentes, só leitura (estabilidade, segurança, desempenho, código morto, MQTT/integrações). As correções foram feitas em seis fatias, uma por grupo de arquivos, checadas na compilação, gravadas na placa (COM7, `app-flash`, dados preservados) e medidas. Dois revisores novos fizeram a revisão adversarial do diff, e os achados deles também foram corrigidos.

## Métricas antes e depois

| Métrica | Antes (`0e3e731`) | Depois | Como medi |
|---|---|---|---|
| Menor RAM interna livre, passando por todas as telas | **7.796 B** | **71.832 B** | `bisect_ram.py`: `!ping` (`min_int`) depois de cada tela |
| RAM interna consumida ao abrir Tarefas (28 itens) / Uso | ~67 KB / ~42 KB | 0 / 0 | idem |
| RAM interna livre em repouso | 124.095 B | 118.835 B | `!ping` |
| PSRAM livre em repouso | 4.084.476 B | 4.018.904 B | `!ping` (sem a galeria do Bento aberta) |
| Falhas HTTP/TLS com o PC fora da LAN | ~50 conexões em 17 min (a cada ~15 s) | 5 em 10 min | log `E` por tag |
| Autoteste do hub | falhava `usage` e `off` | 8/8 | `!h hub test` |
| Autoteste MQTT | OK | OK | `!h mqtt selftest` |
| Reinícios e pânicos em 3 testes de 10 min | — | 0 | `soak.py` |
| Imagem | 1.931.314 B | 1.940.558 B (+9,2 KB) | `idf.py size` |
| DIRAM estática | 122.594 B | 123.362 B (+768 B) | `idf.py size` |
| PC reconhecido fora de casa (Lumen 0.7.34) | "PC desligado" após 20 s sem status | "PC conectado" pela presença | captura da tela Agentes/Uso |

A DIRAM estática já estava em 122.594 B antes da auditoria, acima do teto de 117.874 B da etapa, por causa da interface v2 (`nav.c`, Agenda e as telas novas). A auditoria somou 768 B (prováveis fontes, sem medição por símbolo: estado do portal, lápides de 32 tarefas, presença do Lumen e caches do refresh). O teto da etapa precisa ser revisto com a v2.

**Causa real da RAM interna em 7,8 KB.** Com `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=2048`, todo `malloc` de até 2 KB vai para a RAM interna. O LVGL alocava com o `malloc` da libc, então cada objeto de tela ia para lá: abrir Tarefas com 28 itens consumia ~67 KB. Agora o LVGL usa um alocador próprio na PSRAM (`main/lv_mem_psram.c`, `CONFIG_LV_USE_CUSTOM_MALLOC`). O cJSON também foi para a PSRAM (pico de ~50 KB no histórico), mas era a causa menor. Isso foi achado medindo tela por tela, depois que a primeira correção não explicou o número.

Os 16 buffers de TX do Wi-Fi custam ~24 KB de RAM interna. Antes era 1 buffer, por um valor que o Kconfig tinha cortado sem querer.

## O que mudou

**Estabilidade e memória**
- O LVGL e o cJSON passaram a alocar na PSRAM. Antes, cada objeto de tela e cada nó de JSON iam para a RAM interna, e abrir Tarefas deixava só 7,8 KB livres.
- Deadlock entre clima e IA: o clima segurava o lock enquanto esperava a IA ficar ociosa. Agora espera antes de pegar o lock, que tem timeout de 30 s, e o pedido é devolvido se o timeout estourar.
- Alarmes: recuperam até 10 min de atraso sem disparar duas vezes.
- Log de conversas no SD: rotação em 1 MB. A busca lê também o `.1`.
- IA: alocações nulas viraram erro tratado.
- Alertas de alarme e tarefa fecham qualquer tela por cima, inclusive Uso, Agentes, Agenda e Ajustes. Só o portal em uso fica aberto. Antes, o alarme podia tocar escondido.
- O botão lateral também fecha Ajustes e Wi-Fi. A tela Wi-Fi reaberta vem para a frente.
- `nav_reset` não solta mais o bloqueio de uma sobreposição aberta.
- Release: pânico no watchdog de tarefas, para o aparelho se recuperar sozinho, e sem o teste de PSRAM no boot.

**Rede e sincronização**
- A presença do Lumen (`presenca/lumen`, retida, com LWT) define se o MQTT vale. Presença desconhecida usa a regra antiga de 20 s.
- Polling LAN com backoff exponencial, que zera no primeiro sucesso.
- MQTT reconecta com espera de 5 a 120 s. O Wi-Fi recupera DHCP travado (20 s) e espaça as buscas para 45 s depois de 6 falhas. O segundo servidor SNTP é `a.ntp.br`.
- Tarefas:
  - lápides impedem a volta de uma tarefa apagada offline, com até 32 lápides;
  - edição sem relógio espera o SNTP para ganhar o carimbo;
  - a reconexão não republica tudo;
  - a versão local mais nova é reenviada se o broker tiver a antiga;
  - o JSON pode ir até 16 KB.
- Notificação idêntica em menos de 3 s não toca de novo.

**Segurança**
- O portal de configuração:
  - usa AP WPA2 com senha nova a cada abertura, mostrada na tela e no QR;
  - pede um código de 6 dígitos da tela para salvar, com 5 erros bloqueando a sessão;
  - confere Origin e Host;
  - aceita o broker só com `mqtts://` e o relay só com `https://`;
  - aceita `http://` só em rede local (10/8, 172.16/12, 192.168/16, 100.64/10, `.local` ou nome sem ponto);
  - para sozinho depois de 5 min sem uso.
- Aprovação de comando perigoso: o botão vira "Segure para aprovar" quando o contrato traz `hold_ms` ou o comando é perigoso.

**Interface e desempenho**
- O refresh de 50 ms não repinta texto nem cor iguais.
- O tick do LVGL foi de 1 ms para 5 ms.
- A tela baixa a 30% depois de 5 min parada no Descanso. Toque, alerta, conversa, notificação ou pedido devolvem o brilho.

**Código removido**
- Telas Casa e Pesquisa, que não tinham entrada no uso normal. As ferramentas de voz `pesquisar_web` e `controlar_casa` ficam.
- `ui_back_button`, `hub_agent_ui_open`, os getters do bridge, `HUB_BRIDGE_RELAY` e `hub_agentes_ui_is_open`.
- Harness: saem `ble`, `music`, `home` e `web`; entram `agentes`, `agenda`, `needs_you_pc_only` e `page <0-5>`.

## Conferido e sem problema

- **TLS:** MQTT e HTTPS verificam o certificado pelo bundle.
- **AES-GCM:** IV aleatório de 12 bytes e tag conferida.
- **Logs:** não imprimem segredos.
- **Harness:** fica fora do build de uso.
- **Flash:** gravar NVS a partir de tarefas com pilha na PSRAM não dispara o assert do IDF nesta configuração. O cache só é desligado com páginas de flash mapeadas, e o projeto não mapeia nenhuma.
- **Componentes:** `libpng`, `zlib`, `freetype` e outros do BSP não pesam na imagem (~900 B).

## Pendências e decisões do dono

- **Flash encryption, secure boot e NVS encryption:** os segredos ficam em claro na flash. Ligar é **irreversível** (eFuse) e exige guardar a chave de assinatura. Não foi feito. Decisão do dono.
- **Credenciais compiladas no firmware:** token do ChatGPT, senha do Wi-Fi e senha do broker estão no `.bin` de uso. Falta um caminho de provisionamento pelo portal antes de tirá-las.
- **Aprovação P2 pela LAN:** usa HTTP e a placa não confere o texto contra o `view_sha256`. Quem valida é o PC (HMAC, prazo, uso único). O canal MQTT é cifrado.
- **Payload vazio retido:** quem tem só a credencial do broker, sem a chave da sala, consegue apagar tarefas existentes ou limpar o pedido. Isso vem do contrato atual.
- **Busca de memória:** turnos com mais de 640 bytes ficam invisíveis. A rotação do log já está coberta.
- **SD:** montar o cartão ao abrir a tela de armazenamento bloqueia a interface por algumas centenas de ms.
- **Cabeçalhos de tela:** há cinco cópias. Unificar mexe em posições visuais, então ficou para quando essas telas forem revisadas.
- **Ainda sem teste na placa:**
  - brilho reduzido depois de 5 min reais;
  - recuperação de DHCP travado;
  - backoff com o roteador desligado;
  - alarme atrasado;
  - portal abrindo pelo celular de verdade;
  - "Segure para aprovar" com um pedido real do Claude.
- **Tráfego:** medir o consumo no EMQX por uma hora com o Lumen 0.7.34 antes de dar o Q0 como resolvido.
