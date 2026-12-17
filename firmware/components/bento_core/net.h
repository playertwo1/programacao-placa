#pragma once
#include <stdbool.h>
#include <stddef.h>

// Wi-Fi com várias redes guardadas na NVS (D18): conecta sozinho à rede conhecida de
// melhor sinal. A rede do menuconfig, se houver, entra na lista no primeiro boot.
// Também acerta o relógio pela internet (SNTP).
void net_start(void);

bool net_configured(void);  // há ao menos uma rede guardada
bool net_connected(void);
bool net_time_synced(void);
// IP atual em texto, ou "" sem conexão.
void net_ip(char *buf, size_t len);
// Rede atual ou a que está tentando, ou "".
void net_ssid(char *buf, size_t len);

typedef struct {
    char ssid[33];
    int rssi;
    bool secure;
    bool known;
} net_ap_t;

// Procura redes para a tela de Wi-Fi. net_scan_results devolve -1 enquanto procura.
void net_scan(void);
int net_scan_results(net_ap_t *out, int max);

// Conecta a uma rede nova; ela só é guardada depois de conectar.
void net_connect_new(const char *ssid, const char *password);
// Conecta usando a senha já guardada na NVS para esse SSID. Devolve false se não existir.
bool net_connect_known(const char *ssid);
// Remove uma rede guardada da NVS (e limpa a marcação na última busca). Devolve true se removida.
bool net_forget_known(const char *ssid);
// Cancela uma tentativa de conexão iniciada pela tela.
void net_connect_cancel(void);

typedef enum { NET_NEW_NONE, NET_NEW_TRYING, NET_NEW_OK, NET_NEW_FAILED } net_new_state_t;
net_new_state_t net_new_state(void);

// Liga/desliga rede própria (SoftAP) em paralelo ao STA para o portal de configuração.
// ap_pass: WPA2-PSK, 8 a 63 caracteres (obrigatoria; sem ela a rede nao sobe).
bool net_ap_start(const char *ap_ssid, const char *ap_pass);
void net_ap_stop(void);
bool net_ap_active(void);
