// Liga o núcleo (bento_core) às partes que dependem do produto: hub/Lumen, portal, Wi-Fi e clima.
// Fica no main de propósito: é o único lugar em que o núcleo "enxerga" o resto do firmware.
#include "produto.h"

#include <stdio.h>
#include <string.h>

#include "casa_ui.h"
#include "habitat.h"
#include "hub.h"
#include "mqtt_link.h"
#include "portal.h"
#include "weather.h"
#include "wifi_ui.h"

static void fechar_antes(void)
{
    hub_jobs_fechar();
    if (casa_ui_is_open()) casa_ui_close();
    if (hub_usage_ui_is_open()) hub_usage_ui_close();
    if (hub_agent_ui_is_open()) hub_agent_ui_close();
    if (hub_pair_ui_is_open()) hub_pair_ui_close();
    // portal em uso fica aberto (sessao do celular); o resto da tela Wi-Fi fecha
    if (wifi_ui_is_open() && !portal_active()) wifi_ui_close();
}

static void fechar_depois(void)
{
    if (wifi_ui_is_open()) wifi_ui_open();  // refaz a entrada de volta do portal
}

static void abrir_wifi(void) { wifi_ui_open(); }
static void parear(void) { hub_pair_ui_open(); }
static void cidade(char *saida, size_t n) { weather_get_city(saida, n); }

static void conexoes(char *broker, size_t nb, char *titulo, size_t nt, char *detalhe, size_t nd, char *msgs, size_t nm)
{
    static hub_usage_t uso;  // estático: a struct é grande demais para a pilha do timer
    mqtt_link_status_t st;
    mqtt_link_status(&st);
    if (!st.has_broker) strlcpy(broker, "Broker · Não configurado", nb);
    else if (st.connected) snprintf(broker, nb, "Broker · Conectado · %.28s", st.host);
    else snprintf(broker, nb, "Broker · %s", mqtt_link_state_text());

    bool tem = hub_usage_snapshot(&uso);
    bool on = tem && uso.online;
    strlcpy(titulo, on ? "Lumen online" : "Lumen offline", nt);
    if (!on) strlcpy(detalhe, tem && uso.has_data ? "Sem dados recentes" : "Sem dados do Lumen", nd);
    else snprintf(detalhe, nd, "Origem dos dados · %s", uso.via_mqtt ? "Broker" : (uso.via_relay ? "LAN" : "Local"));

    if (st.last_error[0] && !st.connected) snprintf(msgs, nm, "%.46s", st.last_error);
    else snprintf(msgs, nm, "%lu recebidas · %lu enviadas", (unsigned long)st.rx, (unsigned long)st.tx);
}

static bool contar_trabalhando(unsigned contagem[3])
{
    if (hub_contar_trabalhando(contagem)) return true;
    hab_resumo_t r;
    if (habitat_obter(&r, NULL) == ORBIT_ATUAL) {
        for (int i = 0; i < HAB_N; i++) contagem[i] = r.a[i].trabalhando == 1 ? 1u : 0u;
        return true;
    }
    return false;
}

static const produto_ganchos_t k_ganchos = {
    .fechar_antes = fechar_antes,
    .fechar_depois = fechar_depois,
    .abrir_wifi = abrir_wifi,
    .parear = parear,
    .conexoes = conexoes,
    .cidade = cidade,
    .contar_trabalhando = contar_trabalhando,
};

void produto_ganchos_registrar(void) { produto_registrar(&k_ganchos); }
