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
