// Host unit tests for firmware/main/produto_ganchos.c:
// verifies "Broker", "Relay", and "LAN" labels in conexoes() and saude_linhas().
#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "../main/produto_ganchos.c"

// ---- Stubs ----

static hub_usage_t g_uso;
static bool g_tem_uso = true;
static mqtt_link_status_t g_mqtt_st;
static const produto_ganchos_t *g_registered = NULL;

void produto_registrar(const produto_ganchos_t *g) { g_registered = g; }

bool net_connected(void) { return true; }
void net_ssid(char *b, size_t n) { test_strlcpy(b, "Casa", n); }
void net_ip(char *b, size_t n) { test_strlcpy(b, "192.168.1.10", n); }
bool portal_active(void) { return false; }
void weather_get_city(char *b, size_t n) { test_strlcpy(b, "SP", n); }
bool wifi_ui_is_open(void) { return false; }
void wifi_ui_open(void) {}
void wifi_ui_close(void) {}
void hist_ag_fechar(void) {}
void hub_jobs_fechar(void) {}
bool hub_usage_ui_is_open(void) { return false; }
void hub_usage_ui_close(void) {}
bool hub_agent_ui_is_open(void) { return false; }
void hub_agent_ui_close(void) {}
bool hub_pair_ui_is_open(void) { return false; }
void hub_pair_ui_close(void) {}
void hub_pair_ui_open(void) {}
bool hub_usage_snapshot(hub_usage_t *out)
{
    if (!g_tem_uso) return false;
    *out = g_uso;
    return true;
}
time_t hub_uso_atualizado_em(void) { return 0; }
bool hub_contar_trabalhando(unsigned c[3])
{
    c[0] = c[1] = c[2] = 0;
    return true;
}
bool hub_pedido_pendente(void) { return false; }
void mqtt_link_status(mqtt_link_status_t *out) { *out = g_mqtt_st; }
const char *mqtt_link_state_text(void) { return "Conectado"; }
bool main_alarme_ativo(void) { return false; }

static void assert_origin_label(bool via_mqtt, bool via_relay, const char *expected_origin)
{
    memset(&g_uso, 0, sizeof(g_uso));
    g_tem_uso = true;
    g_uso.has_data = true;
    g_uso.online = true;
    g_uso.via_mqtt = via_mqtt;
    g_uso.via_relay = via_relay;

    char broker[96], titulo[48], detalhe[96], msgs[64];
    conexoes(broker, sizeof(broker), titulo, sizeof(titulo), detalhe, sizeof(detalhe), msgs, sizeof(msgs));

    char expected_detalhe[96];
    snprintf(expected_detalhe, sizeof(expected_detalhe), "Origem dos dados · %s", expected_origin);
    assert(strcmp(titulo, "Lumen online") == 0);
    assert(strcmp(detalhe, expected_detalhe) == 0);

    char sub[96], t[3][48], d[3][96];
    uint32_t cor[3] = {0};
    saude_linhas(sub, sizeof(sub), t, d, cor);
    char expected_saude[48];
    snprintf(expected_saude, sizeof(expected_saude), "Lumen · Online (%s)", expected_origin);
    assert(strcmp(t[2], expected_saude) == 0);
}

int main(void)
{
    memset(&g_mqtt_st, 0, sizeof(g_mqtt_st));
    g_mqtt_st.has_broker = true;
    g_mqtt_st.connected = true;
    test_strlcpy(g_mqtt_st.host, "broker.local", sizeof(g_mqtt_st.host));

    // Broker (via_mqtt=true, regardless of via_relay)
    assert_origin_label(true, false, "Broker");
    assert_origin_label(true, true, "Broker");

    // Relay (via_mqtt=false, via_relay=true)
    assert_origin_label(false, true, "Relay");

    // LAN (via_mqtt=false, via_relay=false)
    assert_origin_label(false, false, "LAN");

    // Offline states
    char broker[96], titulo[48], detalhe[96], msgs[64];
    memset(&g_uso, 0, sizeof(g_uso));
    g_tem_uso = true;
    g_uso.has_data = true;
    g_uso.online = false;
    conexoes(broker, sizeof(broker), titulo, sizeof(titulo), detalhe, sizeof(detalhe), msgs, sizeof(msgs));
    assert(strcmp(titulo, "Lumen offline") == 0);
    assert(strcmp(detalhe, "Sem dados recentes") == 0);

    g_tem_uso = false;
    conexoes(broker, sizeof(broker), titulo, sizeof(titulo), detalhe, sizeof(detalhe), msgs, sizeof(msgs));
    assert(strcmp(titulo, "Lumen offline") == 0);
    assert(strcmp(detalhe, "Sem dados do Lumen") == 0);

    produto_ganchos_registrar();
    assert(g_registered == &k_ganchos);

    printf("test_produto_ganchos: ALL PASSED\n");
    return 0;
}
