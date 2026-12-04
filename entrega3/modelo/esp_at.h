/*
 * esp_at.h - Modelo de comportamiento del ESP-01 (ESP8266) con firmware AT.
 * Entrega final - Internet de las cosas - Gabriel Andres Castillo Garcia
 *
 * Reproduce el subconjunto del juego de comandos AT de Espressif (ESP-AT) que
 * usa el Arduino: arranque ("ready"), eco (ATE0/ATE1), velocidad (AT+UART_CUR /
 * AT+UART_DEF), modo estación (AT+CWMODE), asociación al punto de acceso
 * (AT+CWJAP, con WIFI CONNECTED / WIFI GOT IP), dirección IP (AT+CIFSR),
 * conexión TCP (AT+CIPSTART / AT+CIPCLOSE / CLOSED), envío normal
 * (AT+CIPSEND=<n>, aviso ">", "Recv n bytes", "SEND OK") y recepción
 * (+IPD,<n>:<datos>). También simula la caída y el regreso del punto de acceso
 * (WIFI DISCONNECT y reconexión automática).
 *
 * Es independiente del simulador: la UART a nivel de bit está en uart_sw.h y
 * la red la aporta el anfitrión (sockets TCP reales en simavr, monitor serie en
 * Wokwi). Los tiempos de proceso son parámetros (sección "tiempos").
 */
#ifndef ESP_AT_H
#define ESP_AT_H
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "uart_sw.h"

enum { EV_BOOT, EV_CMD, EV_JOIN1, EV_JOIN2, EV_TCP, EV_SEND, EV_APBACK, EV_N };

typedef struct {
  int (*net_open)(void *h, const char *host, int port);   /* 0 = conectado */
  void (*net_send)(void *h, const uint8_t *d, int n);
  void (*net_close)(void *h);
  void (*sched)(void *h, int ev, uint64_t delay_ns);     /* temporizador del evento ev */
  void (*log)(void *h, const char *s);
  void *h;
} esp_host_t;

typedef struct {
  /* tiempos del modelo (ns) */
  uint64_t t_boot, t_cmd, t_join1, t_join2, t_tcp, t_send, t_apback;
  /* configuración de la red simulada */
  char ssid[33], pass[65], ip[16];
  int ap_on;                         /* punto de acceso disponible */
  int echo;                          /* ATE1 por defecto */
  double baud;                       /* velocidad actual */
  double baud_pending;               /* cambio de velocidad pendiente tras enviar OK */
  /* estado */
  int booted, mode, wifi, tcp, busy;
  char joined_ssid[33];
  char line[300]; int nline;
  char cmd[300];
  int send_left; uint8_t sendbuf[2048]; int nsend;
  char tcp_host[64]; int tcp_port;
  int recv_passive; uint8_t rbuf[5760]; int rlen; int ipd_notified;   /* modo de recepción pasivo */
  /* estadísticas */
  unsigned long n_cmd, n_err, n_send_bytes, n_ipd_bytes, n_join, n_tcp_open;
  uart_sw_t *uart;
  esp_host_t host;
} esp_t;

static inline void esp_out(esp_t *e, const char *s) { uart_sw_write(e->uart, (const uint8_t *)s, (int)strlen(s)); }
static inline void esp_log(esp_t *e, const char *s) { if (e->host.log) e->host.log(e->host.h, s); }

static inline void esp_defaults(esp_t *e) {
  e->t_boot = 300000000ULL;      /* 300 ms hasta "ready" */
  e->t_cmd = 2000000ULL;         /* 2 ms de proceso por comando */
  e->t_join1 = 1500000000ULL;    /* 1,5 s asociación y autenticación WPA2 */
  e->t_join2 = 500000000ULL;     /* 0,5 s DHCP */
  e->t_tcp = 30000000ULL;        /* 30 ms establecimiento TCP (3 vías) */
  e->t_send = 5000000ULL;        /* 5 ms entrega a la pila TCP/IP */
  e->t_apback = 3000000000ULL;   /* 3 s reconexión automática tras volver el AP */
  strcpy(e->ssid, "LAB-IOT"); strcpy(e->pass, "poli2026"); strcpy(e->ip, "192.168.4.23");
  e->ap_on = 1; e->echo = 1; e->baud = 115200; e->baud_pending = 0;
}
static inline void esp_reset(esp_t *e) {
  e->recv_passive = 0; e->rlen = 0; e->ipd_notified = 0;
  e->booted = 0; e->mode = 1; e->wifi = 0; e->tcp = 0; e->busy = 0; e->nline = 0; e->send_left = 0;
  e->joined_ssid[0] = 0; e->echo = 1;
  e->host.sched(e->host.h, EV_BOOT, e->t_boot);
}
static inline void esp_init(esp_t *e, uart_sw_t *u, const esp_host_t *h) {
  e->uart = u; e->host = *h;
  e->n_cmd = e->n_err = e->n_send_bytes = e->n_ipd_bytes = e->n_join = e->n_tcp_open = 0;
  uart_sw_set_baud(u, e->baud);
  esp_reset(e);
}
/* la UART terminó de transmitir: aplicar un cambio de velocidad pendiente */
static inline void esp_tx_idle(esp_t *e) {
  if (e->baud_pending > 0) {
    e->baud = e->baud_pending; e->baud_pending = 0; uart_sw_set_baud(e->uart, e->baud);
    char b[64]; snprintf(b, sizeof b, "UART -> %.0f baudios", e->baud); esp_log(e, b);
  }
}
static inline void esp_ok(esp_t *e) { esp_out(e, "\r\nOK\r\n"); }
static inline void esp_error(esp_t *e) { e->n_err++; esp_out(e, "\r\nERROR\r\n"); }

/* lee un argumento entre comillas: "texto" */
static inline const char *esp_qarg(const char *p, char *dst, int max) {
  if (*p != '"') return NULL;
  p++;
  int n = 0; while (*p && *p != '"') { if (n < max - 1) dst[n++] = *p; p++; }
  dst[n] = 0; if (*p != '"') return NULL; return p + 1;
}

static void esp_exec(esp_t *e, char *c) {
  char b[160];
  e->n_cmd++;
  snprintf(b, sizeof b, "CMD %s", c); esp_log(e, b);
  if (!strcmp(c, "AT")) { esp_ok(e); return; }
  if (!strcmp(c, "ATE0")) { e->echo = 0; esp_ok(e); return; }
  if (!strcmp(c, "ATE1")) { e->echo = 1; esp_ok(e); return; }
  if (!strcmp(c, "AT+RST")) { esp_ok(e); e->tcp = 0; e->wifi = 0; esp_reset(e); return; }
  if (!strcmp(c, "AT+GMR")) {
    esp_out(e, "AT version:2.2.0.0(s-modelo)\r\nSDK version:v3.4\r\ncompile time:modelo Entrega final\r\nBin version:2.2.0(ESP-01 modelo)\r\n");
    esp_ok(e); return;
  }
  if (!strncmp(c, "AT+UART_CUR=", 12) || !strncmp(c, "AT+UART_DEF=", 12)) {
    long bd = atol(c + 12);
    if (bd < 1200 || bd > 921600) { esp_error(e); return; }
    esp_ok(e); e->baud_pending = (double)bd;      /* se aplica al terminar de enviar OK */
    return;
  }
  if (!strcmp(c, "AT+UART_CUR?")) { snprintf(b, sizeof b, "+UART_CUR:%.0f,8,1,0,0\r\n", e->baud); esp_out(e, b); esp_ok(e); return; }
  if (!strncmp(c, "AT+CWMODE=", 10)) { int m = atoi(c + 10); if (m < 0 || m > 3) { esp_error(e); return; } e->mode = m; esp_ok(e); return; }
  if (!strcmp(c, "AT+CWMODE?")) { snprintf(b, sizeof b, "+CWMODE:%d\r\n", e->mode); esp_out(e, b); esp_ok(e); return; }
  if (!strcmp(c, "AT+CIPMUX=0")) { esp_ok(e); return; }
  if (!strncmp(c, "AT+CIPRECVMODE=", 15)) { int m = atoi(c + 15); if (m < 0 || m > 1) { esp_error(e); return; } e->recv_passive = m; esp_ok(e); return; }
  if (!strcmp(c, "AT+CIPRECVMODE?")) { snprintf(b, sizeof b, "+CIPRECVMODE:%d\r\n", e->recv_passive); esp_out(e, b); esp_ok(e); return; }
  if (!strcmp(c, "AT+CIPRECVLEN?")) { snprintf(b, sizeof b, "+CIPRECVLEN:%d,,,,,\r\n", e->rlen); esp_out(e, b); esp_ok(e); return; }
  if (!strncmp(c, "AT+CIPRECVDATA=", 15)) {
    int n = atoi(c + 15);
    if (!e->recv_passive || n <= 0) { esp_error(e); return; }
    if (n > e->rlen) n = e->rlen;
    snprintf(b, sizeof b, "+CIPRECVDATA:%d,", n); esp_out(e, b);
    uart_sw_write(e->uart, e->rbuf, n);
    memmove(e->rbuf, e->rbuf + n, e->rlen - n); e->rlen -= n; e->ipd_notified = 0;
    esp_out(e, "\r\n"); esp_ok(e);
    if (e->rlen > 0) { snprintf(b, sizeof b, "+IPD,%d\r\n", e->rlen); esp_out(e, b); e->ipd_notified = 1; }
    return;
  }
  if (!strncmp(c, "AT+CWJAP=", 9)) {
    char s[33], p[65]; const char *q = esp_qarg(c + 9, s, sizeof s);
    if (!q || *q != ',' || !esp_qarg(q + 1, p, sizeof p) || (e->mode != 1 && e->mode != 3)) { esp_error(e); return; }
    if (e->wifi) { e->wifi = 0; e->tcp = 0; esp_out(e, "WIFI DISCONNECT\r\n"); }
    strcpy(e->joined_ssid, s);
    e->busy = 1;
    e->host.sched(e->host.h, EV_JOIN1, e->t_join1);
    /* el resultado (correcto o error) se decide en EV_JOIN1 */
    strcpy(e->cmd, p);
    return;
  }
  if (!strcmp(c, "AT+CWJAP?")) {
    if (e->wifi) { snprintf(b, sizeof b, "+CWJAP:\"%s\",\"02:00:00:00:00:01\",6,-58\r\n", e->joined_ssid); esp_out(e, b); }
    else esp_out(e, "No AP\r\n");
    esp_ok(e); return;
  }
  if (!strcmp(c, "AT+CWQAP")) { if (e->tcp) { e->tcp = 0; e->host.net_close(e->host.h); esp_out(e, "CLOSED\r\n"); } if (e->wifi) { e->wifi = 0; esp_out(e, "WIFI DISCONNECT\r\n"); } esp_ok(e); return; }
  if (!strcmp(c, "AT+CIFSR")) {
    snprintf(b, sizeof b, "+CIFSR:STAIP,\"%s\"\r\n+CIFSR:STAMAC,\"5c:cf:7f:00:4b:01\"\r\n", e->wifi ? e->ip : "0.0.0.0");
    esp_out(e, b); esp_ok(e); return;
  }
  if (!strcmp(c, "AT+CIPSTATUS")) {
    int st = e->tcp ? 3 : (e->wifi ? 2 : 5);
    snprintf(b, sizeof b, "STATUS:%d\r\n", st); esp_out(e, b);
    if (e->tcp) { snprintf(b, sizeof b, "+CIPSTATUS:0,\"TCP\",\"%s\",%d,50123,0\r\n", e->tcp_host, e->tcp_port); esp_out(e, b); }
    esp_ok(e); return;
  }
  if (!strncmp(c, "AT+CIPSTART=", 12)) {
    char typ[8], h[64]; const char *q = esp_qarg(c + 12, typ, sizeof typ);
    if (!q || *q != ',' || !(q = esp_qarg(q + 1, h, sizeof h)) || *q != ',' || strcmp(typ, "TCP")) { esp_error(e); return; }
    if (e->tcp) { esp_out(e, "ALREADY CONNECTED\r\n"); esp_error(e); return; }
    if (!e->wifi) { esp_error(e); return; }
    strcpy(e->tcp_host, h); e->tcp_port = atoi(q + 1);
    e->busy = 1; e->host.sched(e->host.h, EV_TCP, e->t_tcp);
    return;
  }
  if (!strcmp(c, "AT+CIPCLOSE")) {
    if (!e->tcp) { esp_error(e); return; }
    e->tcp = 0; e->host.net_close(e->host.h); esp_out(e, "CLOSED\r\n"); esp_ok(e); return;
  }
  if (!strncmp(c, "AT+CIPSEND=", 11)) {
    int n = atoi(c + 11);
    if (!e->tcp) { esp_out(e, "link is not valid\r\n"); esp_error(e); return; }
    if (n <= 0 || n > 2048) { esp_error(e); return; }
    e->send_left = n; e->nsend = 0;
    esp_out(e, "\r\nOK\r\n> ");
    return;
  }
  esp_error(e);
}

/* evento programado por el anfitrión */
static void esp_event(esp_t *e, int ev) {
  char b[96];
  switch (ev) {
  case EV_BOOT:
    e->booted = 1; esp_out(e, "\r\nready\r\n"); esp_log(e, "arranque: ready"); break;
  case EV_CMD:
    e->busy = 0; esp_exec(e, e->cmd); break;
  case EV_JOIN1:
    if (!e->ap_on || strcmp(e->joined_ssid, e->ssid)) { esp_out(e, "+CWJAP:3\r\n"); esp_error(e); e->busy = 0; esp_log(e, "Wi-Fi: AP no encontrado"); break; }
    if (strcmp(e->cmd, e->pass)) { esp_out(e, "+CWJAP:2\r\n"); esp_error(e); e->busy = 0; esp_log(e, "Wi-Fi: clave incorrecta"); break; }
    esp_out(e, "WIFI CONNECTED\r\n"); e->host.sched(e->host.h, EV_JOIN2, e->t_join2); break;
  case EV_JOIN2:
    e->wifi = 1; e->n_join++; e->busy = 0; esp_out(e, "WIFI GOT IP\r\n"); esp_ok(e);
    snprintf(b, sizeof b, "Wi-Fi: conectado a %s, IP %s", e->ssid, e->ip); esp_log(e, b); break;
  case EV_TCP:
    e->busy = 0;
    if (e->host.net_open(e->host.h, e->tcp_host, e->tcp_port) == 0) {
      e->tcp = 1; e->n_tcp_open++; esp_out(e, "CONNECT\r\n"); esp_ok(e);
      snprintf(b, sizeof b, "TCP: conectado a %s:%d", e->tcp_host, e->tcp_port); esp_log(e, b);
    } else { esp_error(e); esp_out(e, "CLOSED\r\n"); esp_log(e, "TCP: conexión rechazada"); }
    break;
  case EV_SEND:
    e->busy = 0;
    if (!e->tcp) { esp_out(e, "\r\nSEND FAIL\r\n"); break; }
    e->host.net_send(e->host.h, e->sendbuf, e->nsend); e->n_send_bytes += e->nsend;
    snprintf(b, sizeof b, "\r\nRecv %d bytes\r\n\r\nSEND OK\r\n", e->nsend); esp_out(e, b);
    break;
  case EV_APBACK:
    if (e->ap_on && !e->wifi && e->joined_ssid[0] && !strcmp(e->joined_ssid, e->ssid)) {
      e->wifi = 1; e->n_join++; esp_out(e, "WIFI CONNECTED\r\nWIFI GOT IP\r\n"); esp_log(e, "Wi-Fi: reconexión automática");
    }
    break;
  }
}

/* byte que llega del microcontrolador por la UART */
static void esp_rx(esp_t *e, uint8_t c) {
  if (!e->booted) return;
  if (e->send_left > 0) {                         /* datos de AT+CIPSEND */
    e->sendbuf[e->nsend++] = c;
    if (--e->send_left == 0) { e->busy = 1; e->host.sched(e->host.h, EV_SEND, e->t_send); }
    return;
  }
  if (e->echo) uart_sw_write(e->uart, &c, 1);
  if (c == '\n') {
    if (e->nline && e->line[e->nline - 1] == '\r') e->nline--;
    e->line[e->nline] = 0;
    if (e->nline) {
      if (e->busy) { esp_out(e, "busy p...\r\n"); }
      else { strcpy(e->cmd, e->line); e->busy = 1; e->host.sched(e->host.h, EV_CMD, e->t_cmd); }
    }
    e->nline = 0; return;
  }
  if (e->nline < (int)sizeof e->line - 1) e->line[e->nline++] = (char)c;
}
/* datos que llegan por la red (TCP) */
static inline void esp_net_rx(esp_t *e, const uint8_t *d, int n) {
  if (!e->tcp) return;
  if (e->recv_passive) {                          /* se guarda hasta AT+CIPRECVDATA */
    if (e->rlen + n > (int)sizeof e->rbuf) n = (int)sizeof e->rbuf - e->rlen;
    memcpy(e->rbuf + e->rlen, d, n); e->rlen += n; e->n_ipd_bytes += n;
    if (!e->ipd_notified) { char h[24]; snprintf(h, sizeof h, "+IPD,%d\r\n", e->rlen); esp_out(e, h); e->ipd_notified = 1; }
    return;
  }
  char h[24]; snprintf(h, sizeof h, "\r\n+IPD,%d:", n);
  esp_out(e, h); uart_sw_write(e->uart, d, n); e->n_ipd_bytes += n;
}
/* el servidor cerró la conexión */
static inline void esp_net_closed(esp_t *e) {
  if (!e->tcp) return;
  e->tcp = 0; esp_out(e, "CLOSED\r\n"); esp_log(e, "TCP: cerrada por el servidor");
}
/* el punto de acceso se apaga o vuelve */
static inline void esp_set_ap(esp_t *e, int on) {
  e->ap_on = on;
  if (!on && e->wifi) {
    if (e->tcp) { e->tcp = 0; e->host.net_close(e->host.h); esp_out(e, "CLOSED\r\n"); }
    e->wifi = 0; esp_out(e, "WIFI DISCONNECT\r\n"); esp_log(e, "Wi-Fi: punto de acceso perdido");
  }
  if (on && !e->wifi) e->host.sched(e->host.h, EV_APBACK, e->t_apback);
}
#endif
