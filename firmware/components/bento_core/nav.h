#pragma once
// Navegacao v2 (docs/design/referencias/v2/README.md).
// Faixa horizontal: Uso · Agentes · Descanso · Tarefas · Alarmes · Agenda.
// Cada pagina da faixa (menos o Descanso) e um painel em lv_layer_top() criado
// ao abrir e apagado ao fechar, como ja era antes. O Descanso e a ausencia de
// painel da faixa.
//
// O gesto e detectado no nivel do indev (nav.c), nao em cada objeto: arrastar
// >= 90 px no eixo principal e <= 80 px no outro. Assim que o gesto e
// reconhecido, o toque da mesma sequencia e cancelado (nao gera CLICKED).

#include <stdbool.h>
#include "lvgl.h"
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifdef CONFIG_APP_PROGRAMACAO
typedef enum {
    NAV_USO = 0,
    NAV_AGENTES,
    NAV_DESCANSO,  // Clawd, ponta direita da faixa
    NAV_PAGINAS
} nav_page_t;
#else
typedef enum {
    NAV_USO = 0,
    NAV_AGENTES,
    NAV_DESCANSO,
    NAV_TAREFAS,
    NAV_ALARMES,
    NAV_AGENDA,
    NAV_PAGINAS
} nav_page_t;
#endif

typedef struct {
    void (*open)(void);    // cria o painel da pagina (em lv_layer_top)
    void (*close)(void);   // apaga o painel; deve tolerar ja estar fechado
} nav_page_ops_t;

// Chamado em main.c depois do LVGL e do touch iniciados. Pode ser chamado de
// novo para outro indev (o harness registra o seu touch virtual).
void nav_init(lv_indev_t *touch);

// Cada modulo registra a sua pagina (main.c faz o registro de todas).
void nav_register_page(nav_page_t p, const nav_page_ops_t *ops);

// Vai direto para uma pagina da faixa: fecha detalhes e a pagina atual.
void nav_goto(nav_page_t p);
nav_page_t nav_current(void);

// Pontos da faixa (6 pontos, centros x=205..275 passo 14, y=449).
// on_light=true no Descanso (contorno escuro #34252B sobre o rosto do Bento).
lv_obj_t *nav_dots_create(lv_obj_t *parent, nav_page_t p, bool on_light);

// --- Detalhes e paineis fora da faixa ---------------------------------------
// Quem abre um detalhe (Historico, detalhe de job, tarefa, alarme, evento,
// Configuracoes e subpaineis) empilha a sua funcao de volta. Arrastar para a
// direita desempilha e chama essa funcao, que fecha o detalhe e restaura a
// origem (tela e pagina anteriores). Se o detalhe fechar pelo proprio botao
// (Cancelar, Fechar, Concluir...), chame nav_pop_back(fn) para tirar a entrada.
typedef void (*nav_back_fn)(void);
void nav_push_back(nav_back_fn fn);
void nav_pop_back(nav_back_fn fn);   // remove a entrada mais recente igual a fn
bool nav_back(void);                 // desempilha e chama a funcao de volta atual
bool nav_in_detail(void);

// Sobreposicoes que tomam a tela inteira e tem gestos proprios (P2, Conversa,
// alertas, formatacao do SD) bloqueiam a faixa enquanto estao abertas.
// Contador: cada nav_block(true) precisa de um nav_block(false).
void nav_block(bool on);

// Tela do produto que usa os deslizes laterais por conta própria (ex.: Trabalho): com ela ligada, e sem detalhe
// aberto, esquerda/direita não trocam a faixa e vão para o callback; "para baixo" e a volta de detalhes seguem valendo.
void nav_lateral_livre(bool on, void (*lateral)(int dir));  // dir: +1 esquerda (avança), -1 direita (volta)

// Volta ao Descanso: esvazia a pilha de volta e zera nav_block (o botao
// lateral e os alertas fecham tudo por ui_close_all_overlays).
void nav_reset(void);

// main.c informa se a tela base e o Descanso ocioso (sem Conversa, alerta,
// erro). Sem isso, nenhum gesto da faixa e aceito.
void nav_set_idle_provider(bool (*is_idle)(void));

// Arrastar para baixo no Descanso (sem painel aberto). main.c registra
// settings_ui_open aqui.
void nav_set_swipe_down(void (*fn)(void));

// true se a sequencia de toque atual (ou a que acabou de soltar) virou gesto
// ou pressao longa. Handlers de CLICKED que nao forem cancelados pelo indev
// podem consultar isto.
bool nav_gesture_consumed(void);
void nav_mark_consumed(void);   // pressao longa (ex.: 2 s no Bento) chama isto

#ifdef __cplusplus
}
#endif
