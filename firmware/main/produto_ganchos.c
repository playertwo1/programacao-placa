// Liga o núcleo (bento_core) às partes que dependem do produto: hub/Lumen, portal, Wi-Fi e clima.
// Fica no main de propósito: é o único lugar em que o núcleo "enxerga" o resto do firmware.
#include "produto.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "net.h"
#include "portal.h"
#include "sdkconfig.h"
#include "ui_common.h"
#include "weather.h"
#include "wifi_ui.h"
#include "historico_agentes.h"
#include "hub.h"
#include "mqtt_link.h"

static void fechar_antes(void)
{
    hub_jobs_fechar();
    hist_ag_fechar();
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
static void cidade(char *saida, size_t n) { weather_get_city(saida, n); }

static void parear(void) { hub_pair_ui_open(); }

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
    else snprintf(detalhe, nd, "Origem dos dados · %s", uso.via_mqtt ? "Broker" : (uso.via_relay ? "Relay" : "LAN"));

    if (st.last_error[0] && !st.connected) snprintf(msgs, nm, "%.46s", st.last_error);
    else snprintf(msgs, nm, "%lu recebidas · %lu enviadas", (unsigned long)st.rx, (unsigned long)st.tx);
}

static bool contar_trabalhando(unsigned contagem[3])
{
    return hub_contar_trabalhando(contagem);
}

static void fmt_hhmm(time_t ts, char out[8])
{
    struct tm tm_;
    localtime_r(&ts, &tm_);
    snprintf(out, 8, "%02d:%02d", tm_.tm_hour, tm_.tm_min);
}
static void saude_linhas(char *sub, size_t ns, char t[3][48], char d[3][96], uint32_t cor_t[3])
{
    unsigned c[3] = {0};
    bool tem_agentes = hub_contar_trabalhando(c);
    unsigned trab = c[0] + c[1] + c[2];
    bool pedido = hub_pedido_pendente();

    static hub_usage_t uso;
    bool tem_uso = hub_usage_snapshot(&uso);
    bool uso_on = tem_uso && uso.online;
    time_t uso_em = hub_uso_atualizado_em();
    mqtt_link_status_t st = {0};
    mqtt_link_status(&st);

    bool wifi_ok = net_connected();
    if (!wifi_ok) snprintf(sub, ns, "Sem Wi-Fi · Dados locais");
    else if (uso_on && tem_agentes) snprintf(sub, ns, "PC conectado · Lumen e agentes OK");
    else if (uso_on) snprintf(sub, ns, "PC conectado · Só uso do Lumen");
    else snprintf(sub, ns, "Sem ligação atual com o PC");

    // Linha 1: agentes (o que move o Clawd)
    if (!tem_agentes) {
        snprintf(t[0], 48, "Agentes · Sem dados");
        cor_t[0] = COL_MUTED;
        snprintf(d[0], 96, "O Clawd dorme até o Lumen mandar o status");
    } else if (pedido) {
        snprintf(t[0], 48, "Agentes · Pedido pendente");
        cor_t[0] = COL_AMBER;
        snprintf(d[0], 96, "Claude %u · Codex %u · Antigravity %u", c[0], c[1], c[2]);
    } else {
        snprintf(t[0], 48, trab ? "Agentes · %u trabalhando" : "Agentes · Nenhum trabalhando", trab);
        cor_t[0] = COL_IVORY;
        snprintf(d[0], 96, "Claude %u · Codex %u · Antigravity %u", c[0], c[1], c[2]);
    }

    // Linha 2: Wi-Fi
    if (wifi_ok) {
        char ssid[33] = "", ip[24] = "";
        net_ssid(ssid, sizeof ssid);
        net_ip(ip, sizeof ip);
        snprintf(t[1], 48, "Wi-Fi · %.34s", ssid[0] ? ssid : "Conectado");
        cor_t[1] = COL_IVORY;
        snprintf(d[1], 96, ip[0] ? "IP %.24s" : "Conectado", ip);
    } else {
        snprintf(t[1], 48, "Wi-Fi · Desconectado");
        cor_t[1] = COL_AMBER;
        snprintf(d[1], 96, "Abra Redes Wi-Fi para conectar");
    }

    // Linha 3: Lumen / MQTT
    const char *mqtt_st = !st.has_broker ? "N/C" : st.connected ? "OK" : "Off";
    if (uso_on) {
        const char *via = uso.via_mqtt ? "Broker" : uso.via_relay ? "Relay" : "LAN";
        snprintf(t[2], 48, "Lumen · Online (%s)", via);
        cor_t[2] = COL_IVORY;
        if (uso_em > 0) {
            char um[8];
            fmt_hhmm(uso_em, um);
            snprintf(d[2], 96, "Atualizado %s · MQTT %s", um, mqtt_st);
        } else {
            snprintf(d[2], 96, "Leitura ativa · MQTT %s", mqtt_st);
        }
    } else {
        snprintf(t[2], 48, "Lumen · Offline");
        cor_t[2] = tem_uso ? COL_AMBER : COL_MUTED;
        if (tem_uso && uso_em > 0) {
            char um[8];
            fmt_hhmm(uso_em, um);
            snprintf(d[2], 96, "Dados antigos às %s · MQTT %s", um, mqtt_st);
        } else if (tem_uso) {
            snprintf(d[2], 96, "Dados antigos · MQTT %s", mqtt_st);
        } else {
            snprintf(d[2], 96, "Sem dados · MQTT %s", mqtt_st);
        }
    }
}

extern bool main_alarme_ativo(void);

static const produto_ganchos_t k_ganchos = {
    .fechar_antes = fechar_antes,
    .fechar_depois = fechar_depois,
    .abrir_wifi = abrir_wifi,
    .parear = parear,
    .conexoes = conexoes,
    .contar_trabalhando = contar_trabalhando,
    .saude = saude_linhas,
    .cidade = cidade,
    .alarme_tocando = main_alarme_ativo,
};

void produto_ganchos_registrar(void) { produto_registrar(&k_ganchos); }
