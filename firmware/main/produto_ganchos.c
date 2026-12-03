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
#ifdef CONFIG_APP_TRABALHO
#include "orbit.h"
#include "trabalho_ui.h"
#else
#include "casa_ui.h"
#include "habitat.h"
#include "historico_agentes.h"
#include "hub.h"
#include "mqtt_link.h"
#endif

static void fechar_antes(void)
{
#ifndef CONFIG_APP_TRABALHO
    hub_jobs_fechar();
    hist_ag_fechar();
    casa_ui_galeria_fechar();
    if (casa_ui_is_open()) casa_ui_close();
    if (hub_usage_ui_is_open()) hub_usage_ui_close();
    if (hub_agent_ui_is_open()) hub_agent_ui_close();
    if (hub_pair_ui_is_open()) hub_pair_ui_close();
#else
    if (trabalho_ui_is_open()) trabalho_ui_ocultar(true);
#endif
    // portal em uso fica aberto (sessao do celular); o resto da tela Wi-Fi fecha
    if (wifi_ui_is_open() && !portal_active()) wifi_ui_close();
}

static void fechar_depois(void)
{
    if (wifi_ui_is_open()) wifi_ui_open();  // refaz a entrada de volta do portal
}

static void abrir_wifi(void) { wifi_ui_open(); }
static void cidade(char *saida, size_t n) { weather_get_city(saida, n); }

#ifndef CONFIG_APP_TRABALHO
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
#endif

#ifdef CONFIG_APP_PROGRAMACAO
static const char *gancho_txt(int8_t v)
{
    if (v == 1) return "OK";
    if (v == 0) return "Deslig.";
    return "Indisp.";
}

static void fmt_hhmm(time_t ts, char out[8])
{
    struct tm tm_;
    localtime_r(&ts, &tm_);
    snprintf(out, 8, "%02d:%02d", tm_.tm_hour, tm_.tm_min);
}
static void saude_linhas(char *sub, size_t ns, char t[3][48], char d[3][96], uint32_t cor_t[3])
{
    hab_resumo_t hr = {0};
    time_t hab_em = 0;
    orbit_estado_t he = habitat_obter(&hr, &hab_em);
    hab_saude_t hs = {0};
    habitat_saude_obter(&hs);

    static hub_usage_t uso;
    bool tem_uso = hub_usage_snapshot(&uso);
    bool uso_on = tem_uso && uso.online;
    time_t uso_em = hub_uso_atualizado_em();
    mqtt_link_status_t st = {0};
    mqtt_link_status(&st);

    bool wifi_ok = net_connected();
    if (!wifi_ok) snprintf(sub, ns, "Sem Wi-Fi · Dados locais");
    else if (he == ORBIT_ATUAL && uso_on) snprintf(sub, ns, "PC conectado · Habitat e Lumen OK");
    else if (he == ORBIT_ATUAL) snprintf(sub, ns, "PC conectado · Só Habitat");
    else if (uso_on) snprintf(sub, ns, "PC conectado · Só Lumen");
    else snprintf(sub, ns, "Sem ligação atual com o PC");

    char hm[8] = "--:--";
    if (hab_em > 0) fmt_hhmm(hab_em, hm);

    // Linha 1: Habitat (HTTP)
    if (he == ORBIT_ATUAL) {
        snprintf(t[0], 48, "Habitat · Atualizado %s", hm);
        cor_t[0] = COL_IVORY;
        if (hs.ultimo_http == 200) snprintf(d[0], 96, "Rede local · HTTP 200");
        else snprintf(d[0], 96, "Leitura ativa · %s", hm);
    } else if (he == ORBIT_DESATUALIZADO) {
        snprintf(t[0], 48, "Habitat · Desatualizado às %s", hm);
        cor_t[0] = COL_AMBER;
        if (hs.ultimo_http == 503) snprintf(d[0], 96, "App fechado (HTTP 503) · Última %s", hm);
        else if (hs.ultimo_http && hs.ultimo_http != 200) snprintf(d[0], 96, "HTTP %d · Última às %s", hs.ultimo_http, hm);
        else snprintf(d[0], 96, "Leitura antiga (%s) · Sem animação", hm);
    } else {
        snprintf(t[0], 48, "Habitat · Indisponível");
        cor_t[0] = COL_MUTED;
        if (!hs.configurado) snprintf(d[0], 96, "URL não configurada");
        else if (hs.ultimo_http == 503) snprintf(d[0], 96, "App do Habitat fechado (HTTP 503)");
        else if (hs.ultimo_http == 401 || hs.ultimo_http == 403) snprintf(d[0], 96, "Chave recusada (HTTP %d)", hs.ultimo_http);
        else if (hs.ultimo_http != 0) snprintf(d[0], 96, "Sem resposta (HTTP %d)", hs.ultimo_http);
        else snprintf(d[0], 96, "Aguardando primeira leitura");
    }

    // Linha 2: Ganchos (dado antigo nunca aparece como atual)
    if (he == ORBIT_NUNCA) {
        snprintf(t[1], 48, "Ganchos · Indisponível");
        cor_t[1] = COL_MUTED;
        snprintf(d[1], 96, "Aguardando resumo do Habitat");
    } else if (he == ORBIT_DESATUALIZADO) {
        snprintf(t[1], 48, "Ganchos · Desatualizado");
        cor_t[1] = COL_AMBER;
        snprintf(d[1], 96, "Última leitura às %s (não atual)", hm);
    } else {
        int ok = 0, falha = 0;
        for (int i = 0; i < HAB_N; i++) {
            if (hr.a[i].ganchos == 1) ok++;
            else if (hr.a[i].ganchos == 0) falha++;
        }
        if (falha > 0) {
            snprintf(t[1], 48, "Ganchos · Com falha");
            cor_t[1] = COL_RED;
        } else if (ok == HAB_N) {
            snprintf(t[1], 48, "Ganchos · Todos OK");
            cor_t[1] = COL_IVORY;
        } else if (ok > 0) {
            snprintf(t[1], 48, "Ganchos · Parcial");
            cor_t[1] = COL_AMBER;
        } else {
            snprintf(t[1], 48, "Ganchos · Indisponível");
            cor_t[1] = COL_MUTED;
        }
        snprintf(d[1], 96, "Claude: %s · Codex: %s · AG: %s",
                 gancho_txt(hr.a[0].ganchos), gancho_txt(hr.a[1].ganchos), gancho_txt(hr.a[2].ganchos));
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
static int tema_casa(int novo_tema)
{
    if (novo_tema >= 0 && novo_tema <= 3) {
        habitat_definir_tema(novo_tema);
        casa_ui_tick();
    }
    return habitat_obter_tema();
}
static void abrir_galeria_casa(void) { casa_ui_galeria_abrir(); }
#endif

#ifdef CONFIG_APP_TRABALHO
static void fmt_hhmm_trab(time_t ts, char out[8])
{
    struct tm tm_;
    localtime_r(&ts, &tm_);
    snprintf(out, 8, "%02d:%02d", tm_.tm_hour, tm_.tm_min);
}

static void trabalho_saude_linhas(char *sub, size_t ns, char t[3][48], char d[3][96], uint32_t cor_t[3])
{
    orbit_saude_t s = {0};
    orbit_saude_obter(&s);
    orbit_resumo_t r = {0};
    time_t rec = 0;
    orbit_estado_t est = orbit_obter(&r, &rec);

    if (!s.conectado_wifi) snprintf(sub, ns, "Sem Wi-Fi · Dados locais");
    else if (est == ORBIT_ATUAL) snprintf(sub, ns, "Orbit conectado · Sincronizado");
    else if (!s.configurado) snprintf(sub, ns, "Orbit não configurado");
    else snprintf(sub, ns, "Sem resposta atual do Orbit");

    if (s.conectado_wifi) {
        char ip[24] = "";
        net_ip(ip, sizeof ip);
        snprintf(t[0], 48, "Wi-Fi · %.34s", s.ssid[0] ? s.ssid : "Conectado");
        cor_t[0] = COL_IVORY;
        snprintf(d[0], 96, ip[0] ? "IP %.24s" : "Conectado", ip);
    } else {
        snprintf(t[0], 48, "Wi-Fi · Desconectado");
        cor_t[0] = COL_AMBER;
        snprintf(d[0], 96, "Abra Redes Wi-Fi para conectar");
    }

    char hm[8] = "--:--";
    if (rec > 0) fmt_hhmm_trab(rec, hm);
    if (est == ORBIT_ATUAL) {
        snprintf(t[1], 48, "Orbit · Atualizado %s", hm);
        cor_t[1] = COL_IVORY;
    } else if (est == ORBIT_DESATUALIZADO) {
        snprintf(t[1], 48, "Orbit · Desatualizado às %s", hm);
        cor_t[1] = COL_AMBER;
    } else {
        snprintf(t[1], 48, "Orbit · Indisponível");
        cor_t[1] = COL_MUTED;
    }
    snprintf(d[1], 96, "%.95s", s.configurado ? s.url : "URL não configurada");

    if (!s.configurado) {
        snprintf(t[2], 48, "Serviço · N/C");
        cor_t[2] = COL_MUTED;
        snprintf(d[2], 96, "Configure via portal ou !orbit");
    } else if (s.ultimo_http == 200 || s.ultimo_http == 304) {
        snprintf(t[2], 48, "Serviço · HTTP %d", s.ultimo_http);
        cor_t[2] = COL_IVORY;
        int msgs = orbit_mensagens_qtd();
        snprintf(d[2], 96, "Retornos: %d · Fila: %d", r.pend_hoje >= 0 ? r.pend_hoje : 0, msgs);
    } else if (s.ultimo_http == 401 || s.ultimo_http == 403) {
        snprintf(t[2], 48, "Chave recusada (HTTP %d)", s.ultimo_http);
        cor_t[2] = COL_RED;
        snprintf(d[2], 96, "Confira device.secret / NVS key");
    } else if (s.ultimo_http > 0) {
        snprintf(t[2], 48, "Serviço · HTTP %d", s.ultimo_http);
        cor_t[2] = COL_AMBER;
        snprintf(d[2], 96, "Aguardando resposta válida");
    } else {
        snprintf(t[2], 48, "Serviço · Offline");
        cor_t[2] = COL_AMBER;
        snprintf(d[2], 96, "Verifique OrbitCompanion (:8090)");
    }
}
#endif

extern bool main_alarme_ativo(void);

static const produto_ganchos_t k_ganchos = {
    .fechar_antes = fechar_antes,
    .fechar_depois = fechar_depois,
    .abrir_wifi = abrir_wifi,
#ifndef CONFIG_APP_TRABALHO
    .parear = parear,
    .conexoes = conexoes,
    .contar_trabalhando = contar_trabalhando,
#endif
#ifdef CONFIG_APP_PROGRAMACAO
    .saude = saude_linhas,
    .tema_casa = tema_casa,
    .abrir_galeria_casa = abrir_galeria_casa,
#elif defined(CONFIG_APP_TRABALHO)
    .saude = trabalho_saude_linhas,
#endif
    .cidade = cidade,
    .alarme_tocando = main_alarme_ativo,
};

void produto_ganchos_registrar(void) { produto_registrar(&k_ganchos); }
