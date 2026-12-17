#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_http_server.h"
#include "esp_event.h"
#include "esp_sntp.h"
#include "lwip/sockets.h"
#include "lwip/netdb.h"
#include "lwip/dns.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"

#define PORTAL_IDLE_US (5LL * 60 * 1000000)
#define SCAN_MIN_INTERVAL_US (5LL * 1000000)
#define CODE_MAX_FAILS 5
#define PORTAL_HTML_BUF_SIZE 32768
#define PORTAL_SCAN_BUF_SIZE 4096
#define PORTAL_SCAN_MAX_APS 20
#define PORTAL_BODY_MAX_LEN 4096
#define PORTAL_DNS_PORT 53
#define PORTAL_DNS_MAX_PKT 512
static char s_ap_pass[9];
static char s_code[7];
static volatile int64_t s_last_req_us;

static httpd_handle_t s_server = NULL;

static esp_err_t handle_get_root(httpd_req_t *req) {
    char ssid_esc[65] = "";
    char wifi_saved[128] = "";
    char html[PORTAL_HTML_BUF_SIZE];
    int n = 0;
    int w = 0;
    bool html_ok = true;

    w = snprintf(
        html + n, (size_t)(PORTAL_HTML_BUF_SIZE - n),
        "<!DOCTYPE html><html><head><title>Portal</title></head><body>"
        "<form id=\"f\" method=\"post\" action=\"/save\" novalidate>"
        "<section class=\"card\"><h2>Essencial (Wi-Fi e PC)</h2>"
        "<label for=\"code\">Código mostrado na tela da placa</label>"
        "<input id=\"code\" name=\"code\" inputmode=\"numeric\" maxlength=\"6\" placeholder=\"123456\" autocomplete=\"off\" aria-describedby=\"hint-code\" required>"
        "<p id=\"hint-code\" class=\"hint\">6 dígitos (ex.: 123456).</p>"
        "<div class=\"whead\"><span>Rede Wi-Fi (SSID)</span>"
        "<button id=\"btn_scan\" class=\"wref\" type=\"button\">↻ Atualizar redes</button></div>"
        "<div id=\"wifi_list\" class=\"wlist\" role=\"group\" aria-label=\"Redes Wi-Fi próximas\">"
        "<div class=\"wmsg\">Procurando redes Wi-Fi...</div></div>"
        "<button id=\"btn_manual\" class=\"wlink\" type=\"button\" aria-expanded=\"false\">Outra rede (digitar SSID manualmente)</button>"
        "<div id=\"manual_box\" class=\"mbox\" hidden>"
        "<label for=\"ssid\">Nome da rede (SSID)</label>"
        "<input id=\"ssid\" name=\"ssid\" maxlength=\"32\" value=\"%s\" placeholder=\"Digite o nome exato da rede Wi-Fi\" aria-describedby=\"hint-ssid\">"
        "<p id=\"hint-ssid\" class=\"hint\">Deixe vazio para manter a rede atual.</p>"
        "</div>"
        "<div class=\"lbl\"><label for=\"pass\">Senha do Wi-Fi</label>%s</div>"
        "<div class=\"pwrap\">"
        "<input id=\"pass\" name=\"pass\" type=\"password\" maxlength=\"64\" placeholder=\"••••••••\" aria-describedby=\"hint-pass\">"
        "<button id=\"btn_eye\" class=\"peye\" type=\"button\" aria-label=\"Mostrar ou ocultar senha\">👁</button>"
        "</div>"
        "<p id=\"hint-pass\" class=\"hint\">Deixe vazio para manter.</p>",
        ssid_esc, wifi_saved);
    if (w < 0 || w >= PORTAL_HTML_BUF_SIZE) {
        html_ok = false;
    } else {
        n += w;
    }

    if (html_ok) {
        int rem = PORTAL_HTML_BUF_SIZE - n;
        w = snprintf(
            html + n, (size_t)rem,
            "<label for=\"usage_url\">Tokenserver do PC</label>"
            "<input id=\"usage_url\" name=\"usage_url\" maxlength=\"127\" value=\"%s\" placeholder=\"http://192.168.1.10:8737/api/tokens\" aria-describedby=\"hint-usage_url\">"
            "<p id=\"hint-usage_url\" class=\"hint\">https:// ou http:// local.</p>"
            "</section></form></body></html>",
            "");
        if (w < 0 || w >= rem) {
            html_ok = false;
        } else {
            n += w;
        }
    }

    httpd_resp_send(req, html, n);
    return ESP_OK;
}
