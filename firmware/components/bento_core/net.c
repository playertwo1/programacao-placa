#include "net.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "persist.h"

#include "sdkconfig.h"

#define MAX_KNOWN    8
#define MAX_SCAN     20
#define RETRIES      3          // tentativas na mesma rede antes de procurar outra
#define RESCAN_US    (10 * 1000 * 1000)
#define RESCAN_SLOW_US (45 * 1000 * 1000)  // depois de ~6 buscas sem rede
#define SLOW_AFTER   6
#define DHCP_US      (20 * 1000 * 1000)    // conectou no AP mas nao veio IP

typedef struct {
    char ssid[33];
    char pass[65];
} known_t;

static const char *TAG = "net";
static esp_netif_t *s_netif, *s_ap_netif;
static SemaphoreHandle_t s_lock;
static esp_timer_handle_t s_rescan, s_dhcp;
static persist_debounce_t s_known_db;
static int s_fail_n;  // buscas/ciclos seguidos sem conectar

static SemaphoreHandle_t s_known_mtx;  // protege s_known entre known_add (eventos) e known_save (timer)
static known_t s_known[MAX_KNOWN];
static int s_known_n;

static volatile bool s_connected, s_started, s_ap_active;
static char s_cur_ssid[33];
static int s_tries;

static net_ap_t s_scan[MAX_SCAN];
static volatile int s_scan_n = 0;  // -1 = procurando
static volatile bool s_user_scan;

static known_t s_new;  // rede que o usuário digitou
static volatile net_new_state_t s_new_state;

// ---------- redes guardadas ----------

static void known_load(void)
{
    nvs_handle_t h;
    size_t len = sizeof(s_known);
    s_known_n = 0;
    if (nvs_open("wifi", NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_blob(h, "known", s_known, &len) == ESP_OK) s_known_n = len / sizeof(known_t);
        nvs_close(h);
    }
}

static void known_save(void)
{
    nvs_handle_t h;
    if (nvs_open("wifi", NVS_READWRITE, &h) != ESP_OK) return;
    xSemaphoreTake(s_known_mtx, portMAX_DELAY);  // known_add roda na tarefa de eventos
    if (s_known_n == 0) nvs_erase_key(h, "known");
    else nvs_set_blob(h, "known", s_known, s_known_n * sizeof(known_t));
    xSemaphoreGive(s_known_mtx);
    nvs_commit(h);
    nvs_close(h);
}

// Põe a rede no topo da lista (substitui a senha se já existia).
static void known_add(const char *ssid, const char *pass)
{
    int i;
    xSemaphoreTake(s_known_mtx, portMAX_DELAY);
    for (i = 0; i < s_known_n && strcmp(s_known[i].ssid, ssid) != 0; i++) {}
    if (i == s_known_n) i = s_known_n < MAX_KNOWN ? s_known_n++ : MAX_KNOWN - 1;
    memmove(&s_known[1], &s_known[0], i * sizeof(known_t));
    strlcpy(s_known[0].ssid, ssid, sizeof(s_known[0].ssid));
    strlcpy(s_known[0].pass, pass, sizeof(s_known[0].pass));
    xSemaphoreGive(s_known_mtx);
    persist_debounce_kick(&s_known_db);  // grava no timer, nao na tarefa de eventos (pilha curta)
}

static const known_t *known_find(const char *ssid)
{
    for (int i = 0; i < s_known_n; i++) {
        if (strcmp(s_known[i].ssid, ssid) == 0) return &s_known[i];
    }
    return NULL;
}

static bool known_copy(const char *ssid, known_t *out)
{
    if (!ssid || !ssid[0] || !s_known_mtx) return false;
    bool found = false;
    xSemaphoreTake(s_known_mtx, portMAX_DELAY);
    const known_t *k = known_find(ssid);
    if (k) {
        if (out) *out = *k;
        found = true;
    }
    xSemaphoreGive(s_known_mtx);
    return found;
}

// ---------- conexão ----------

static void connect_to(const char *ssid, const char *pass)
{
    wifi_config_t cfg = {0};
    strlcpy((char *)cfg.sta.ssid, ssid, sizeof(cfg.sta.ssid));
    strlcpy((char *)cfg.sta.password, pass, sizeof(cfg.sta.password));
    strlcpy(s_cur_ssid, ssid, sizeof(s_cur_ssid));
    s_tries = 0;
    esp_wifi_disconnect();
    esp_wifi_set_config(WIFI_IF_STA, &cfg);
    ESP_LOGI(TAG, "conectando a \"%s\"", ssid);
    esp_wifi_connect();
}

static void start_scan(bool user)
{
    if (user) s_user_scan = true;
    s_scan_n = -1;
    wifi_scan_config_t sc = {.show_hidden = false};
    esp_err_t err = esp_wifi_scan_start(&sc, false);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "não consegui procurar redes (%s)", esp_err_to_name(err));
        s_scan_n = 0;
        esp_timer_start_once(s_rescan, ++s_fail_n >= SLOW_AFTER ? RESCAN_SLOW_US : RESCAN_US);
    }
}

static void on_rescan(void *arg)
{
    if (!s_connected && s_new_state != NET_NEW_TRYING) start_scan(false);
}

// Sem IP (DHCP travado ou IP perdido): reassocia. O ASSOC_LEAVE do disconnect e ignorado no handler.
static void on_dhcp_timeout(void *arg)
{
    if (s_connected || s_new_state == NET_NEW_TRYING || s_user_scan) return;
    ESP_LOGW(TAG, "sem IP apos associar: reconectando");
    esp_wifi_disconnect();
    esp_wifi_connect();
}

static void on_scan_done(void)
{
    uint16_t n = MAX_SCAN;
    wifi_ap_record_t *recs = calloc(MAX_SCAN, sizeof(wifi_ap_record_t));
    if (!recs || esp_wifi_scan_get_ap_records(&n, recs) != ESP_OK) n = 0;

    // Resultados para a tela (sem repetir a mesma rede de vários roteadores)
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int out = 0;
    for (int i = 0; i < n; i++) {
        const char *ssid = (const char *)recs[i].ssid;
        if (!ssid[0]) continue;
        bool dup = false;
        for (int j = 0; j < out; j++) dup |= strcmp(s_scan[j].ssid, ssid) == 0;
        if (dup) continue;
        strlcpy(s_scan[out].ssid, ssid, sizeof(s_scan[out].ssid));
        s_scan[out].rssi = recs[i].rssi;
        s_scan[out].secure = recs[i].authmode != WIFI_AUTH_OPEN;
        s_scan[out].known = known_copy(ssid, NULL);
        out++;
    }
    s_scan_n = out;
    s_user_scan = false;
    xSemaphoreGive(s_lock);

    // Sem conexão: escolhe a rede conhecida de melhor sinal (a lista vem ordenada por sinal).
    if (!s_connected && s_new_state != NET_NEW_TRYING) {
        known_t best = {0};
        bool found = false;
        for (int i = 0; i < n && !found; i++) found = known_copy((const char *)recs[i].ssid, &best);
        if (found) {
            connect_to(best.ssid, best.pass);
            memset(&best, 0, sizeof(best));
        } else if (s_known_n) {
            ESP_LOGW(TAG, "nenhuma rede conhecida ao alcance");
            esp_timer_start_once(s_rescan, ++s_fail_n >= SLOW_AFTER ? RESCAN_SLOW_US : RESCAN_US);
        }
    }
    free(recs);
}

static bool is_auth_failure(uint8_t reason)
{
    return reason == WIFI_REASON_AUTH_FAIL || reason == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT ||
           reason == WIFI_REASON_HANDSHAKE_TIMEOUT || reason == WIFI_REASON_CONNECTION_FAIL ||
           reason == WIFI_REASON_AUTH_EXPIRE;
}

static void on_time_sync(struct timeval *tv) { ESP_LOGI(TAG, "hora sincronizada"); }

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        s_started = true;
        if (s_known_n) start_scan(false);
        else ESP_LOGW(TAG, "nenhuma rede guardada: cadastre pela tela");
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        on_scan_done();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *d = data;
        bool was = s_connected;
        s_connected = false;
        esp_timer_stop(s_dhcp);
        if (d->reason == WIFI_REASON_ASSOC_LEAVE) return;  // nós mesmos desconectamos para trocar de rede
        ESP_LOGW(TAG, "Wi-Fi caiu (motivo %d)", d->reason);
        if (s_new_state == NET_NEW_TRYING) {
            if (is_auth_failure(d->reason) || ++s_tries >= RETRIES) {
                ESP_LOGW(TAG, "rede nova não conectou");
                memset(&s_new, 0, sizeof(s_new));
                s_new_state = NET_NEW_FAILED;
                s_cur_ssid[0] = '\0';
                start_scan(false);  // volta às redes guardadas
            } else {
                esp_wifi_connect();
            }
        } else if (s_user_scan && s_scan_n == -1) {
            // a tela está procurando redes; o fim da busca decide a próxima conexão
        } else if (was || ++s_tries < RETRIES) {
            if (was) s_tries = 0;
            esp_wifi_connect();
        } else {
            s_cur_ssid[0] = '\0';
            if (++s_fail_n >= SLOW_AFTER) esp_timer_start_once(s_rescan, RESCAN_SLOW_US);  // roteador sumiu
            else start_scan(false);  // procura outra rede conhecida
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        esp_timer_stop(s_dhcp);
        esp_timer_start_once(s_dhcp, DHCP_US);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_LOST_IP) {
        ESP_LOGW(TAG, "IP perdido");
        s_connected = false;
        esp_timer_stop(s_dhcp);
        esp_timer_start_once(s_dhcp, 3 * 1000 * 1000);  // da uma chance do DHCP renovar sozinho
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        s_connected = true;
        s_tries = 0;
        s_fail_n = 0;
        esp_timer_stop(s_dhcp);
        ESP_LOGI(TAG, "conectado a \"%s\"", s_cur_ssid);
        if (s_new_state == NET_NEW_TRYING) {
            known_add(s_new.ssid, s_new.pass);
            memset(&s_new, 0, sizeof(s_new));
            s_new_state = NET_NEW_OK;
        }
    }
}

void net_start(void)
{
    // Horário de Brasília (UTC-3, sem horário de verão)
    setenv("TZ", "<-03>3", 1);
    tzset();
    s_lock = xSemaphoreCreateMutex();
    s_known_mtx = xSemaphoreCreateMutex();

    persist_debounce_init(&s_known_db, "known_save", known_save);
    known_load();
    if (sizeof(CONFIG_WIFI_SSID) > 1 && !known_find(CONFIG_WIFI_SSID)) {
        // A rede do menuconfig entra no fim da lista, sem passar à frente das cadastradas.
        if (s_known_n < MAX_KNOWN) {
            strlcpy(s_known[s_known_n].ssid, CONFIG_WIFI_SSID, sizeof(s_known[0].ssid));
            strlcpy(s_known[s_known_n].pass, CONFIG_WIFI_PASSWORD, sizeof(s_known[0].pass));
            s_known_n++;
            known_save();
        }
    }
    ESP_LOGI(TAG, "%d rede(s) guardada(s)", s_known_n);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_netif = esp_netif_create_default_wifi_sta();
    s_ap_netif = esp_netif_create_default_wifi_ap();

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));  // as redes ficam na nossa lista
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_LOST_IP, on_event, NULL));

    const esp_timer_create_args_t t = {.callback = on_rescan, .name = "wifi_rescan"};
    ESP_ERROR_CHECK(esp_timer_create(&t, &s_rescan));
    const esp_timer_create_args_t td = {.callback = on_dhcp_timeout, .name = "wifi_dhcp"};
    ESP_ERROR_CHECK(esp_timer_create(&td, &s_dhcp));

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());

#if CONFIG_LWIP_SNTP_MAX_SERVERS >= 2
    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(2, ESP_SNTP_SERVER_LIST("pool.ntp.org", "a.ntp.br"));
#else
    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
#endif
    sntp.sync_cb = on_time_sync;
    ESP_ERROR_CHECK(esp_netif_sntp_init(&sntp));
}

bool net_configured(void) { return s_known_n > 0; }
bool net_connected(void) { return s_connected; }

bool net_time_synced(void)
{
    // Antes de sincronizar o relógio começa em 1970.
    return time(NULL) > 1700000000;
}

void net_ip(char *buf, size_t len)
{
    buf[0] = '\0';
    esp_netif_ip_info_t info;
    if (s_connected && s_netif && esp_netif_get_ip_info(s_netif, &info) == ESP_OK) {
        snprintf(buf, len, IPSTR, IP2STR(&info.ip));
    }
}

void net_ssid(char *buf, size_t len) { strlcpy(buf, s_cur_ssid, len); }

void net_scan(void)
{
    if (!s_started) return;
    if (!s_connected) esp_wifi_disconnect();  // não dá para procurar enquanto tenta conectar
    esp_timer_stop(s_rescan);
    s_fail_n = 0;
    start_scan(true);
}

int net_scan_results(net_ap_t *out, int max)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int n = s_scan_n;
    if (n > max) n = max;
    if (n > 0) memcpy(out, s_scan, n * sizeof(net_ap_t));
    xSemaphoreGive(s_lock);
    return n;
}

void net_connect_new(const char *ssid, const char *password)
{
    strlcpy(s_new.ssid, ssid, sizeof(s_new.ssid));
    strlcpy(s_new.pass, password, sizeof(s_new.pass));
    s_new_state = NET_NEW_TRYING;
    s_user_scan = false;
    s_fail_n = 0;
    esp_timer_stop(s_rescan);
    connect_to(s_new.ssid, s_new.pass);
}

bool net_connect_known(const char *ssid)
{
    known_t k = {0};
    if (!known_copy(ssid, &k)) return false;
    net_connect_new(k.ssid, k.pass);
    memset(&k, 0, sizeof(k));
    return true;
}

bool net_forget_known(const char *ssid)
{
    if (!ssid || !ssid[0] || !s_known_mtx) return false;
    bool removed = false;
    xSemaphoreTake(s_known_mtx, portMAX_DELAY);
    for (int i = 0; i < s_known_n; i++) {
        if (strcmp(s_known[i].ssid, ssid) == 0) {
            if (i < s_known_n - 1) {
                memmove(&s_known[i], &s_known[i + 1], (s_known_n - i - 1) * sizeof(known_t));
            }
            s_known_n--;
            memset(&s_known[s_known_n], 0, sizeof(known_t));
            removed = true;
            break;
        }
    }
    xSemaphoreGive(s_known_mtx);
    if (!removed) return false;

    persist_debounce_kick(&s_known_db);

    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        for (int i = 0; i < s_scan_n; i++) {
            if (strcmp(s_scan[i].ssid, ssid) == 0) s_scan[i].known = false;
        }
        xSemaphoreGive(s_lock);
    }

    if (s_started && strcmp(s_cur_ssid, ssid) == 0) {
        s_cur_ssid[0] = '\0';
        esp_wifi_disconnect();
    }
    ESP_LOGI(TAG, "rede removida: \"%s\"", ssid);
    return true;
}

void net_connect_cancel(void)
{
    bool was_trying = (s_new_state == NET_NEW_TRYING);
    s_new_state = NET_NEW_NONE;
    memset(&s_new, 0, sizeof(s_new));
    if (!was_trying) return;
    if (s_dhcp) esp_timer_stop(s_dhcp);
    s_cur_ssid[0] = '\0';
    if (s_started) esp_wifi_disconnect();
    ESP_LOGI(TAG, "conexão cancelada");
}

net_new_state_t net_new_state(void) { return s_new_state; }

bool net_ap_start(const char *ap_ssid, const char *ap_pass)
{
    if (!s_started || !s_ap_netif) return false;
    if (!ap_pass || strlen(ap_pass) < 8 || strlen(ap_pass) > 63) return false;
    if (s_ap_active) return true;
    wifi_config_t ap = {0};
    const char *name = (ap_ssid && ap_ssid[0]) ? ap_ssid : "Programacao-Placa";
    strlcpy((char *)ap.ap.ssid, name, sizeof(ap.ap.ssid));
    ap.ap.ssid_len = strlen((const char *)ap.ap.ssid);
    wifi_ap_record_t sta_info;
    ap.ap.channel = (s_connected && esp_wifi_sta_get_ap_info(&sta_info) == ESP_OK &&
                     sta_info.primary >= 1 && sta_info.primary <= 13)
                        ? sta_info.primary
                        : 1;
    ap.ap.max_connection = 1;
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    strlcpy((char *)ap.ap.password, ap_pass, sizeof(ap.ap.password));
    if (esp_wifi_set_mode(WIFI_MODE_APSTA) != ESP_OK) return false;
    if (esp_wifi_set_config(WIFI_IF_AP, &ap) != ESP_OK) {
        esp_wifi_set_mode(WIFI_MODE_STA);
        return false;
    }
    // RFC 8910 (DHCP Option 114): informa o URI do portal cativo para iOS e Android abrirem automaticamente.
    static const char captive_uri[] = "http://192.168.4.1/";
    esp_err_t dhcps_err = esp_netif_dhcps_stop(s_ap_netif);
    if (dhcps_err == ESP_OK || dhcps_err == ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
        esp_err_t opt_err = esp_netif_dhcps_option(
            s_ap_netif, ESP_NETIF_OP_SET, ESP_NETIF_CAPTIVEPORTAL_URI,
            (void *)captive_uri, strlen(captive_uri));
        if (opt_err != ESP_OK) {
            ESP_LOGW(TAG, "falha ao definir DHCP Option 114 (%s)", esp_err_to_name(opt_err));
        }
        esp_err_t start_err = esp_netif_dhcps_start(s_ap_netif);
        if (start_err != ESP_OK && start_err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED) {
            ESP_LOGW(TAG, "falha ao reiniciar DHCPS (%s)", esp_err_to_name(start_err));
        }
    } else {
        ESP_LOGW(TAG, "falha ao pausar DHCPS para Option 114 (%s)", esp_err_to_name(dhcps_err));
    }
    s_ap_active = true;
    ESP_LOGI(TAG, "rede própria ligada: \"%s\" canal %d (192.168.4.1)", name, ap.ap.channel);
    return true;
}

void net_ap_stop(void)
{
    if (!s_ap_active) return;
    s_ap_active = false;
    esp_wifi_set_mode(WIFI_MODE_STA);
    ESP_LOGI(TAG, "rede própria desligada");
}

bool net_ap_active(void) { return s_ap_active; }
