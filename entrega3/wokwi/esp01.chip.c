// ARCHIVO GENERADO por build_chip.sh: núcleo compartido (modelo/uart_sw.h, modelo/esp_at.h) + anfitrión Wokwi
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
/*
 * uart_sw.h - UART asíncrona 8N1 a nivel de bit, independiente del simulador.
 * Entrega final - Internet de las cosas - Gabriel Andres Castillo Garcia
 *
 * Se usa en el modelo del ESP-01 de los dos simuladores (chip de Wokwi y banco
 * simavr). Trabaja en nanosegundos de tiempo simulado:
 *   - Transmisión: genera cada bit con su duración exacta (1e9 / baudios) sobre
 *     la línea TX, acumulando el tiempo ideal para no arrastrar redondeos.
 *   - Recepción: detecta el flanco de bajada del bit de inicio y muestrea la
 *     línea RX en el centro de cada bit (1,5; 2,5; ... 9,5 periodos). Si el bit
 *     de parada no está en alto se cuenta un error de trama.
 * El anfitrión (simulador) aporta: escribir/leer la línea, programar y cancelar
 * temporizadores y entregar el tiempo actual.
 */
#ifndef UART_SW_H
#define UART_SW_H
#include <stdint.h>

typedef struct uart_sw uart_sw_t;
typedef struct {
  void (*set_tx)(void *h, int level);
  int (*get_rx)(void *h);
  void (*sched)(void *h, int timer, uint64_t delay_ns);   /* programa un temporizador */
  void (*cancel)(void *h, int timer);
  uint64_t (*now_ns)(void *h);
  void (*on_byte)(void *h, uint8_t b);                     /* byte recibido */
  void (*on_tx_idle)(void *h);                             /* cola de transmisión vacía */
  void *h;
  int timer_tx, timer_rx;                                  /* identificadores de temporizador */
} uart_sw_host_t;

#define UART_TXQ 4096
struct uart_sw {
  uart_sw_host_t host;
  double baud_tx, baud_rx;
  double skew;                      /* factor de reloj del dispositivo (1.0 = exacto) */
  /* transmisión */
  uint8_t q[UART_TXQ]; int qh, qt;
  int tx_bit;                       /* -1 reposo, 0 inicio, 1..8 datos, 9 parada */
  uint8_t tx_byte; double tx_t0; int tx_k;
  /* recepción */
  int rx_bit; uint8_t rx_byte; double rx_t0;
  /* estadísticas */
  unsigned long n_tx, n_rx, n_frame_err;
};

static inline double uart_period(double baud) { return 1e9 / baud; }

static inline void uart_sw_init(uart_sw_t *u, const uart_sw_host_t *h, double baud) {
  u->host = *h; u->baud_tx = u->baud_rx = baud; u->skew = 1.0;
  u->qh = u->qt = 0; u->tx_bit = -1; u->rx_bit = -1;
  u->n_tx = u->n_rx = u->n_frame_err = 0;
  u->host.set_tx(u->host.h, 1);
}
static inline void uart_sw_set_baud(uart_sw_t *u, double baud) { u->baud_tx = u->baud_rx = baud; }
static inline int uart_sw_tx_busy(uart_sw_t *u) { return u->tx_bit >= 0 || u->qh != u->qt; }

static void uart_sw__tx_next(uart_sw_t *u) {
  /* programa el siguiente borde respecto del tiempo ideal del byte */
  double per = uart_period(u->baud_tx * u->skew);
  double ideal = u->tx_t0 + per * (u->tx_k + 1);
  double now = (double)u->host.now_ns(u->host.h);
  double d = ideal - now; if (d < 1) d = 1;
  u->tx_k++;
  u->host.sched(u->host.h, u->host.timer_tx, (uint64_t)(d + 0.5));
}
static inline void uart_sw__tx_start(uart_sw_t *u) {
  u->tx_byte = u->q[u->qt]; u->qt = (u->qt + 1) % UART_TXQ;
  u->tx_bit = 0; u->tx_k = 0; u->tx_t0 = (double)u->host.now_ns(u->host.h);
  u->host.set_tx(u->host.h, 0);                  /* bit de inicio */
  uart_sw__tx_next(u);
}
static inline void uart_sw_write(uart_sw_t *u, const uint8_t *d, int n) {
  for (int i = 0; i < n; i++) { u->q[u->qh] = d[i]; u->qh = (u->qh + 1) % UART_TXQ; }
  if (u->tx_bit < 0 && u->qh != u->qt) uart_sw__tx_start(u);
}
/* llamar cuando vence host.timer_tx */
static inline void uart_sw_tx_tick(uart_sw_t *u) {
  if (u->tx_bit < 0) return;
  u->tx_bit++;
  if (u->tx_bit <= 8) { u->host.set_tx(u->host.h, (u->tx_byte >> (u->tx_bit - 1)) & 1); uart_sw__tx_next(u); }
  else if (u->tx_bit == 9) { u->host.set_tx(u->host.h, 1); uart_sw__tx_next(u); }   /* parada */
  else {
    u->n_tx++; u->tx_bit = -1;
    if (u->qh != u->qt) uart_sw__tx_start(u);
    else if (u->host.on_tx_idle) u->host.on_tx_idle(u->host.h);
  }
}
/* llamar en cada cambio de la línea RX */
static inline void uart_sw_rx_edge(uart_sw_t *u, int level) {
  if (u->rx_bit >= 0 || level) return;            /* solo flanco de bajada en reposo */
  u->rx_bit = 0; u->rx_byte = 0; u->rx_t0 = (double)u->host.now_ns(u->host.h);
  u->host.sched(u->host.h, u->host.timer_rx, (uint64_t)(uart_period(u->baud_rx * u->skew) * 1.5 + 0.5));
}
/* llamar cuando vence host.timer_rx */
static inline void uart_sw_rx_tick(uart_sw_t *u) {
  if (u->rx_bit < 0) return;
  int v = u->host.get_rx(u->host.h);
  double per = uart_period(u->baud_rx * u->skew);
  if (u->rx_bit < 8) { if (v) u->rx_byte |= (uint8_t)(1u << u->rx_bit); }
  if (u->rx_bit == 8) {                            /* bit de parada */
    u->rx_bit = -1;
    if (!v) { u->n_frame_err++; return; }
    u->n_rx++;
    u->host.on_byte(u->host.h, u->rx_byte);
    if (!u->host.get_rx(u->host.h)) uart_sw_rx_edge(u, 0);   /* nuevo inicio ya presente */
    return;
  }
  u->rx_bit++;
  double ideal = u->rx_t0 + per * (u->rx_bit + 1.5);
  double d = ideal - (double)u->host.now_ns(u->host.h); if (d < 1) d = 1;
  u->host.sched(u->host.h, u->host.timer_rx, (uint64_t)(d + 0.5));
}
#endif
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
// =============================================================================
// Chip personalizado para Wokwi: ESP-01 (ESP8266) con firmware AT - modelo
// Entrega final - Internet de las cosas - Gabriel Andres Castillo Garcia
//
// El ESP-01 que trae Wokwi no ejecuta firmware (no responde a comandos AT), por
// eso se construyó este modelo con la API de chips. Comparte el núcleo con el
// banco simavr (uart_sw.h + esp_at.h, incluidos arriba de este archivo):
//   * TX/RX: UART a nivel de bit generada y muestreada por el chip, así la
//     SoftwareSerial del Arduino trabaja con señales reales en D2/D3.
//   * La "red": el monitor serie hace de servidor TCP remoto. Lo que el Arduino
//     envía con AT+CIPSEND aparece en el monitor y lo que se escribe en el
//     monitor llega al Arduino como datos TCP.
//   * servidorAuto=1: el chip incluye un servidor automático que confirma cada
//     telemetría (ACK) y ejecuta una prueba con comandos; el resultado se
//     imprime en la consola de chips (Chips Console).
//   * DBG: recibe el puerto serie USB del Arduino (D1) y lo muestra en la consola
//     (DBG_TX no se usa; la API exige un pin de transmisión).
//   * Controles: "wifi" (punto de acceso encendido/apagado) y "servidor"
//     (acepta o rechaza conexiones TCP).
// =============================================================================
#include "wokwi-api.h"

enum { T_UTX = EV_N, T_URX, T_POLL, T_ACK, T_SCRIPT, T_NTIMERS };

typedef struct { void *chip; int id; } tctx_t;
typedef struct {
  pin_t tx, rx;
  timer_t timers[T_NTIMERS]; tctx_t tctx[T_NTIMERS];
  uart_sw_t u; esp_t e;
  uart_dev_t link, dbg;
  uint32_t a_auto, a_wifi, a_srv; int auto_mode;   // a_*: identificadores de atributo
  int last_wifi, last_srv, srv_up;
  // servidor automático
  int auto_step, auto_cmds_sent, auto_resp, auto_ok, auto_tel, auto_ack;
  uint64_t t_cmd_sent; double lat_sum, lat_min, lat_max; int lat_n;
  char out_line[128]; int nout;           // línea en curso enviada por el Arduino (TCP)
  char in_line[128]; int nin;             // línea escrita en el monitor
  char dbg_line[128]; int ndbg;
  char ack_pending[24];
  int resumen_impreso;
  uint8_t lq[2048]; int lqh, lqt, lbusy;  // cola hacia el monitor serie
} chip_t;

static chip_t *G;
static double ts(void) { return (double)get_sim_nanos() / 1e9; }

// ---------------- anfitrión de la UART ----------------
static void h_set_tx(void *h, int lv) { chip_t *c = h; pin_write(c->tx, lv ? HIGH : LOW); }
static int h_get_rx(void *h) { chip_t *c = h; return pin_read(c->rx) == HIGH; }
static void h_sched(void *h, int id, uint64_t ns) { chip_t *c = h; timer_start_ns(c->timers[id], ns ? ns : 1, false); }
static void h_cancel(void *h, int id) { chip_t *c = h; timer_stop(c->timers[id]); }
static uint64_t h_now(void *h) { (void)h; return get_sim_nanos(); }
static void h_byte(void *h, uint8_t b) { chip_t *c = h; esp_rx(&c->e, b); }
static void h_idle(void *h) { chip_t *c = h; esp_tx_idle(&c->e); }
static void on_rx_pin(void *user_data, pin_t pin, uint32_t value) { (void)pin; chip_t *c = user_data; uart_sw_rx_edge(&c->u, value == HIGH); }

// ---------------- monitor serie = servidor remoto ----------------
// uart_write solo acepta datos cuando la transmisión anterior terminó: cola propia
static void link_kick(chip_t *c) {
  if (c->lbusy || c->lqh == c->lqt) return;
  int n = (c->lqh > c->lqt) ? c->lqh - c->lqt : (int)sizeof c->lq - c->lqt;
  if (uart_write(c->link, c->lq + c->lqt, (uint32_t)n)) { c->lbusy = n; }
}
static void on_link_done(void *user_data) {
  chip_t *c = user_data; c->lqt = (c->lqt + c->lbusy) % (int)sizeof c->lq; c->lbusy = 0; link_kick(c);
}
static void link_write(chip_t *c, const uint8_t *d, int n) {
  for (int i = 0; i < n; i++) { int nx = (c->lqh + 1) % (int)sizeof c->lq; if (nx == c->lqt) break; c->lq[c->lqh] = d[i]; c->lqh = nx; }
  link_kick(c);
}
static void link_print(chip_t *c, const char *s) { link_write(c, (const uint8_t *)s, (int)strlen(s)); }
static void srv_send_line(chip_t *c, const char *s) {        // servidor -> Arduino por TCP
  char b[64]; int n = snprintf(b, sizeof b, "%s\n", s);
  esp_net_rx(&c->e, (const uint8_t *)b, n);
  if (c->auto_mode) { char m[80]; snprintf(m, sizeof m, "[servidor] -> %s\n", s); link_print(c, m); }
}
static const char *AUTO_CMDS[] = { "V1", "R1", "V=128", "R=64", "STATUS", "PING", "ALL0", "XYZ", "V=300", "ALL1", "v0", "R0" };
#define N_AUTO (int)(sizeof AUTO_CMDS / sizeof AUTO_CMDS[0])

static void auto_line_from_arduino(chip_t *c, const char *l) {
  if (!strncmp(l, "T,", 2)) {
    c->auto_tel++;
    const char *p = l + 2; char seq[16]; int k = 0; while (*p && *p != ',' && k < 15) seq[k++] = *p++; seq[k] = 0;
    snprintf(c->ack_pending, sizeof c->ack_pending, "ACK,%s", seq);
    timer_start(c->timers[T_ACK], 20000, false);           // el servidor responde 20 ms después
    return;
  }
  if (c->t_cmd_sent) {                                     // respuesta a un comando de la prueba
    double lat = (double)(get_sim_nanos() - c->t_cmd_sent) / 1e6;
    c->auto_resp++; c->t_cmd_sent = 0;
    c->lat_sum += lat; if (!c->lat_n || lat < c->lat_min) c->lat_min = lat; if (lat > c->lat_max) c->lat_max = lat; c->lat_n++;
    printf("[%8.3f s] servidor: respuesta '%s' en %.1f ms\n", ts(), l, lat);
  }
}
static int h_open(void *h, const char *host, int port) {
  chip_t *c = h;
  if (!c->srv_up) { printf("[%8.3f s] red: el servidor %s:%d rechaza la conexión\n", ts(), host, port); return -1; }
  char m[96]; snprintf(m, sizeof m, "\n[TCP] conexión desde %s hacia %s:%d\n", c->e.ip, host, port); link_print(c, m);
  if (c->auto_mode && !c->auto_step) { c->auto_step = 1; timer_start(c->timers[T_SCRIPT], 3000000, false); }
  return 0;
}
static void h_send(void *h, const uint8_t *d, int n) {
  chip_t *c = h;
  if (!c->auto_mode) link_write(c, d, n);
  for (int i = 0; i < n; i++) {
    char ch = (char)d[i];
    if (ch == '\n') {
      c->out_line[c->nout] = 0;
      if (c->auto_mode) { char m[150]; snprintf(m, sizeof m, "[arduino]  <- %s\n", c->out_line); link_print(c, m); auto_line_from_arduino(c, c->out_line); }
      c->nout = 0;
    } else if (ch != '\r' && c->nout < 126) c->out_line[c->nout++] = ch;
  }
}
static void h_close(void *h) { chip_t *c = h; link_print(c, "\n[TCP] conexión cerrada por el ESP-01\n"); }
static void h_log(void *h, const char *s) { (void)h; printf("[%8.3f s] ESP-01: %s\n", ts(), s); }

// texto escrito en el monitor (modo manual): se entrega por líneas como datos TCP
static void on_link_rx(void *user_data, uint8_t byte) {
  chip_t *c = user_data;
  if (c->auto_mode) return;
  if (byte == '\r') return;
  if (byte == '\n') {
    c->in_line[c->nin] = 0;
    if (c->nin && c->e.tcp) srv_send_line(c, c->in_line);
    else if (c->nin) link_print(c, "[sin conexión TCP con el Arduino]\n");
    c->nin = 0; return;
  }
  if (c->nin < 120) c->in_line[c->nin++] = (char)byte;
}
// puerto serie USB del Arduino (D1) -> consola de chips
static void on_dbg_rx(void *user_data, uint8_t byte) {
  chip_t *c = user_data;
  if (byte == '\r') return;
  if (byte == '\n') { c->dbg_line[c->ndbg] = 0; printf("[%8.3f s] Arduino: %s\n", ts(), c->dbg_line); c->ndbg = 0; return; }
  if (c->ndbg < 126) c->dbg_line[c->ndbg++] = (char)byte;
}

static void on_timer(void *user_data) {
  tctx_t *t = user_data; chip_t *c = t->chip;
  switch (t->id) {
  case T_UTX: uart_sw_tx_tick(&c->u); break;
  case T_URX: uart_sw_rx_tick(&c->u); break;
  case T_POLL: {
    int w = attr_read(c->a_wifi) ? 1 : 0, s = attr_read(c->a_srv) ? 1 : 0;
    if (w != c->last_wifi) { c->last_wifi = w; esp_set_ap(&c->e, w); printf("[%8.3f s] control: punto de acceso %s\n", ts(), w ? "ENCENDIDO" : "APAGADO"); }
    if (s != c->last_srv) {
      c->last_srv = s; c->srv_up = s; printf("[%8.3f s] control: servidor %s\n", ts(), s ? "disponible" : "caído");
      if (!s && c->e.tcp) { esp_net_closed(&c->e); link_print(c, "\n[TCP] el servidor cerró la conexión\n"); }
    }
    break; }
  case T_ACK:
    if (c->ack_pending[0] && c->e.tcp) { srv_send_line(c, c->ack_pending); c->auto_ack++; }
    c->ack_pending[0] = 0;
    break;
  case T_SCRIPT:
    if (c->auto_cmds_sent < N_AUTO) {
      if (c->e.tcp) { srv_send_line(c, AUTO_CMDS[c->auto_cmds_sent]); c->auto_cmds_sent++; c->t_cmd_sent = get_sim_nanos(); }
      timer_start(c->timers[T_SCRIPT], 1500000, false);
    } else if (!c->resumen_impreso) {
      c->resumen_impreso = 1;
      printf("[%8.3f s] RESUMEN prueba: comandos=%d respuestas=%d latencia media=%.1f ms (min %.1f, max %.1f) telemetrias=%d ACK=%d errores_trama=%lu\n",
             ts(), c->auto_cmds_sent, c->auto_resp, c->lat_n ? c->lat_sum / c->lat_n : 0, c->lat_min, c->lat_max, c->auto_tel, c->auto_ack, c->u.n_frame_err);
    }
    break;
  default:
    if (t->id >= 0 && t->id < EV_N) esp_event(&c->e, t->id);
  }
}

void chip_init(void) {
  chip_t *c = calloc(1, sizeof(chip_t)); G = c;
  c->tx = pin_init("TX", OUTPUT_HIGH);
  c->rx = pin_init("RX", INPUT_PULLUP);
  pin_init("VCC", INPUT); pin_init("GND", INPUT); pin_init("CH_PD", INPUT);
  c->a_auto = attr_init("servidorAuto", 1);
  c->a_wifi = attr_init("wifi", 1);
  c->a_srv = attr_init("servidor", 1);
  uint32_t a_baud = attr_init("baudInicial", 115200);
  c->auto_mode = attr_read(c->a_auto) != 0;
  for (int i = 0; i < T_NTIMERS; i++) {
    c->tctx[i].chip = c; c->tctx[i].id = i;
    const timer_config_t tc = { .callback = on_timer, .user_data = &c->tctx[i] };
    c->timers[i] = timer_init(&tc);
  }
  const uart_config_t lk = { .tx = pin_init("LINK_TX", OUTPUT_HIGH), .rx = pin_init("LINK_RX", INPUT_PULLUP), .baud_rate = 115200, .rx_data = on_link_rx, .write_done = on_link_done, .user_data = c };
  c->link = uart_init(&lk);
  const uart_config_t dg = { .tx = pin_init("DBG_TX", OUTPUT_HIGH), .rx = pin_init("DBG", INPUT_PULLUP), .baud_rate = 115200, .rx_data = on_dbg_rx, .user_data = c };
  c->dbg = uart_init(&dg);
  const pin_watch_config_t wc = { .edge = BOTH, .pin_change = on_rx_pin, .user_data = c };
  pin_watch(c->rx, &wc);
  uart_sw_host_t uh = { h_set_tx, h_get_rx, h_sched, h_cancel, h_now, h_byte, h_idle, c, T_UTX, T_URX };
  uart_sw_init(&c->u, &uh, (double)attr_read(a_baud));
  esp_host_t eh = { h_open, h_send, h_close, h_sched, h_log, c };
  esp_defaults(&c->e); c->e.baud = (double)attr_read(a_baud);
  c->last_wifi = 1; c->last_srv = 1; c->srv_up = 1;
  esp_init(&c->e, &c->u, &eh);
  timer_start(c->timers[T_POLL], 50000, true);
  printf("ESP-01 (modelo AT) listo: UART %u baudios, punto de acceso \"%s\", servidor %s\n",
         attr_read(a_baud), c->e.ssid, attr_read(c->a_auto) ? "automático (prueba)" : "= monitor serie");
}
