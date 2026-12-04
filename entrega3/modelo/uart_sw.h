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
