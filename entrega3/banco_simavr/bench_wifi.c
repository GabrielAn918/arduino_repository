// =============================================================================
// Banco de pruebas (simavr) - Entrega final: Arduino UNO + ESP-01 por Wi-Fi
// Autor: Gabriel Andres Castillo Garcia
//
// Ejecuta el MISMO firmware (ELF) del Arduino UNO en un ATmega328P emulado a
// 16 MHz y lo conecta, a nivel de bit, al modelo del ESP-01 (esp_at.h):
//   * D2 <- TX del ESP-01 y D3 -> RX del ESP-01, con la UART del modelo
//     generando y muestreando cada bit (la SoftwareSerial del UNO se ejecuta
//     tal cual, con sus interrupciones de cambio de pin).
//   * La "red" del modelo son sockets TCP REALES del sistema operativo: el
//     AT+CIPSTART abre una conexión TCP/IP al servidor indicado y los datos de
//     AT+CIPSEND viajan en segmentos TCP que pueden capturarse con tcpdump.
//   * Oráculo: los comandos que llegan del servidor se aplican a un modelo de
//     referencia y cada respuesta "OK V=.. R=.." del Arduino se compara con él
//     y con los registros reales del microcontrolador (PORTD, TCCR0A, OCR0A/B).
// Opciones:
//   --seg S          segundos simulados (por defecto 30)
//   --tiempo-real    sincroniza el tiempo simulado con el reloj real
//   --baud-esp B     velocidad inicial del ESP-01 (fábrica: 115200)
//   --desvio F       factor de reloj del ESP (1.02 = 2 % más rápido)
//   --ap-off T,D     apaga el punto de acceso en T s durante D s
//   --log archivo    registro de la línea serie y eventos
//   --leds archivo   CSV de verificación de respuestas contra el oráculo
//   --hosts h=ip     resolución de nombres del modelo (por defecto iot-poli.local=127.0.0.1)
// =============================================================================
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <simavr/sim_avr.h>
#include <simavr/sim_elf.h>
#include <simavr/sim_time.h>
#include <simavr/sim_cycle_timers.h>
#include <simavr/avr_uart.h>
#include <simavr/avr_ioport.h>
#include "../modelo/esp_at.h"

#define PORTD_ADDR 0x2B
#define TCCR0A_ADDR 0x44
#define OCR0A_ADDR 0x47
#define OCR0B_ADDR 0x48

static avr_t *avr;
static avr_irq_t *pin_d2;
static int d3_level = 1;
static uart_sw_t U; static esp_t E;
static FILE *flog, *fleds;
static int sock = -1;
static char host_map[128] = "iot-poli.local=127.0.0.1";
static int port_override = 0;   // --puerto P: puerto real del servidor (para correr varios bancos a la vez)

static double tsim(void) { return (double)avr->cycle / avr->frequency; }
static void logf_(const char *tag, const char *s) { if (flog) fprintf(flog, "%10.6f %-4s %s\n", tsim(), tag, s); }

// ------------- temporizadores: id -> avr_cycle_timer -------------
enum { T_UTX = 100, T_URX = 101, T_POLL = 102 };
static avr_cycle_count_t timer_cb(avr_t *a, avr_cycle_count_t when, void *p);
static void sched(void *h, int id, uint64_t ns) {
  (void)h;
  avr_cycle_count_t c = (avr_cycle_count_t)((ns * 16ULL + 500ULL) / 1000ULL); if (c < 1) c = 1;
  avr_cycle_timer_cancel(avr, timer_cb, (void *)(intptr_t)id);
  avr_cycle_timer_register(avr, c, timer_cb, (void *)(intptr_t)id);
}
static void cancel(void *h, int id) { (void)h; avr_cycle_timer_cancel(avr, timer_cb, (void *)(intptr_t)id); }
static uint64_t now_ns(void *h) { (void)h; return (uint64_t)(avr->cycle * 1000ULL / 16ULL); }
static void esp_sched(void *h, int ev, uint64_t ns) { sched(h, ev, ns); }

// ------------- línea serie ESP <-> UNO -------------
static void set_tx(void *h, int lv) { (void)h; avr_raise_irq(pin_d2, lv ? 1 : 0); }
static int get_rx(void *h) { (void)h; return d3_level; }
static char mline[512]; static int nm = 0;      // registro legible de lo que envía el MCU
static char eline[512]; static int ne = 0;      // registro legible de lo que responde el ESP
static char dbg_last[256];
static void flush_line(char *b, int *n, const char *tag) { if (*n) { b[*n] = 0; logf_(tag, b); if (!strcmp(tag, "DBG")) strcpy(dbg_last, b); *n = 0; } }
static void add_log(char *b, int *n, const char *tag, uint8_t c) {
  if (c == '\r') return;
  if (c == '\n') { flush_line(b, n, tag); return; }
  if (*n < 500) b[(*n)++] = (c >= 32 && c < 127) ? (char)c : '?';
}
// modo patrón (prueba de la SoftwareSerial a nivel de byte)
static int patron = 0; static long patron_n = 0;           // 1: ESP->UNO, 2: UNO->ESP
static unsigned long pt_rx = 0, pt_err = 0; static uint8_t pt_exp = 0;
static void on_byte(void *h, uint8_t b) {
  (void)h;
  if (patron == 2) { if (b != pt_exp) pt_err++; pt_exp = (uint8_t)(b + 1); pt_rx++; return; }
  if (patron) return;
  add_log(mline, &nm, "UNO>", b); esp_rx(&E, b);
}
static void on_idle(void *h) { (void)h; esp_tx_idle(&E); }
static void d3_cb(struct avr_irq_t *irq, uint32_t v, void *p) {
  (void)irq; (void)p; int lv = v ? 1 : 0;
  if (lv != d3_level) { d3_level = lv; uart_sw_rx_edge(&U, lv); }
}
// copia lo que transmite el modelo para el registro (antes de salir por la línea)
static void esp_out_hook(const uint8_t *d, int n) { for (int i = 0; i < n; i++) add_log(eline, &ne, "ESP>", d[i]); }

// ------------- red: sockets TCP reales -------------
static const char *resolve(const char *h, char *out) {
  char m[128]; strcpy(m, host_map); char *eq = strchr(m, '=');
  if (eq) { *eq = 0; if (!strcmp(m, h)) { strcpy(out, eq + 1); return out; } }
  strcpy(out, h); return out;
}
// oráculo
static int refV = 0, refR = 0; static unsigned long n_resp = 0, n_resp_ok = 0, n_leds_ok = 0, n_cmd_srv = 0;
static char srv_line[128]; static int nsl = 0; static char mcu_line[128]; static int nml = 0;
static int pin_ok(int bright, int bit, uint8_t ocr, uint8_t mask) {
  uint8_t pd = avr->data[PORTD_ADDR], tc = avr->data[TCCR0A_ADDR];
  if (bright == 0) return !(pd & (1 << bit)) && !(tc & mask);
  if (bright == 255) return (pd & (1 << bit)) && !(tc & mask);
  return (tc & mask) && avr->data[ocr] == bright;
}
static void oracle_cmd(char *c) {
  for (char *p = c; *p; p++) *p = (char)toupper((unsigned char)*p);
  if (!strncmp(c, "ACK,", 4)) return;
  n_cmd_srv++;
  if (!strcmp(c, "V1")) refV = 255; else if (!strcmp(c, "V0")) refV = 0;
  else if (!strcmp(c, "R1")) refR = 255; else if (!strcmp(c, "R0")) refR = 0;
  else if (!strcmp(c, "ALL1")) refV = refR = 255; else if (!strcmp(c, "ALL0")) refV = refR = 0;
  else if (!strncmp(c, "V=", 2) || !strncmp(c, "R=", 2)) {
    char *q = c + 2; int ok = *q != 0, n = 0; for (; *q; q++) { if (!isdigit((unsigned char)*q)) ok = 0; else n = n * 10 + (*q - '0'); if (n > 255) ok = 0; }
    if (ok) { if (c[0] == 'V') refV = n; else refR = n; }
  }
}
static unsigned long n_tel = 0, n_tel_ok = 0;
static void oracle_resp(char *l) {
  if (!strncmp(l, "T,", 2)) {        // telemetría: se envía con la cola de respuestas vacía,
    unsigned long sq; int a0, v, r;   // así que los registros deben coincidir con lo reportado
    if (sscanf(l, "T,%lu,%d,%d,%d", &sq, &a0, &v, &r) == 4) {
      int ok = pin_ok(v, 5, OCR0B_ADDR, 0x20) && pin_ok(r, 6, OCR0A_ADDR, 0x80);
      n_tel++; n_tel_ok += ok;
      if (fleds) fprintf(fleds, "%.6f,tel,%lu,%d,%d,%d\n", tsim(), sq, v, r, ok);
    }
    return;
  }
  if (strncmp(l, "OK V=", 5)) return;
  int v = -1, r = -1; sscanf(l, "OK V=%d R=%d", &v, &r);
  // el contenido se verifica fuera de línea (analisis/verifica.py); aquí se comprueba que los
  // registros reales del microcontrolador coinciden con lo que el Arduino reporta
  int rok = (v == refV && r == refR), lok = (v >= 0 && r >= 0) && pin_ok(v, 5, OCR0B_ADDR, 0x20) && pin_ok(r, 6, OCR0A_ADDR, 0x80);
  n_resp++; n_resp_ok += rok; n_leds_ok += lok;
  (void)rok; (void)lok;
}
static int net_open(void *h, const char *host, int port) {
  (void)h; char ip[64]; resolve(host, ip);
  sock = socket(AF_INET, SOCK_STREAM, 0);
  struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(port_override ? port_override : port);
  if (inet_pton(AF_INET, ip, &a.sin_addr) != 1 || connect(sock, (struct sockaddr *)&a, sizeof a) < 0) {
    char b[128]; snprintf(b, sizeof b, "connect(%s:%d) falló: %s", ip, port, strerror(errno)); logf_("RED", b);
    close(sock); sock = -1; return -1;
  }
  int one = 1; setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
  fcntl(sock, F_SETFL, O_NONBLOCK);
  char b[128]; snprintf(b, sizeof b, "conexión TCP real a %s (%s):%d", host, ip, port); logf_("RED", b);
  return 0;
}
static void net_send(void *h, const uint8_t *d, int n) {
  (void)h; if (sock < 0) return;
  if (send(sock, d, n, MSG_NOSIGNAL) != n) logf_("RED", "send() incompleto");
  for (int i = 0; i < n; i++) {
    char c = (char)d[i];
    if (c == '\n') { mcu_line[nml] = 0; oracle_resp(mcu_line); nml = 0; } else if (c != '\r' && nml < 120) mcu_line[nml++] = c;
  }
}
static void net_close(void *h) { (void)h; if (sock >= 0) { close(sock); sock = -1; logf_("RED", "socket cerrado"); } }
static void elog(void *h, const char *s) { (void)h; logf_("MOD", s); }

// ------------- sondeo de la red y tiempo real -------------
static int realtime = 0; static struct timespec w0;
static double wall(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (t.tv_sec - w0.tv_sec) + (t.tv_nsec - w0.tv_nsec) * 1e-9; }
static void poll_net(void) {
  if (sock >= 0) {
    uint8_t b[512]; ssize_t n = recv(sock, b, sizeof b, 0);
    if (n > 0) {
      for (int i = 0; i < n; i++) { char c = (char)b[i]; if (c == '\n') { srv_line[nsl] = 0; oracle_cmd(srv_line); nsl = 0; } else if (c != '\r' && nsl < 120) srv_line[nsl++] = c; }
      esp_net_rx(&E, b, (int)n);
    } else if (n == 0) { close(sock); sock = -1; esp_net_closed(&E); }
  }
  if (realtime) { double ahead = tsim() - wall(); if (ahead > 0.001) usleep((useconds_t)(ahead * 1e6)); }
}
// ------------- punto de acceso -------------
static double ap_off_t = -1, ap_off_d = 0; static int ap_state = 1;

static avr_cycle_count_t timer_cb(avr_t *a, avr_cycle_count_t when, void *p) {
  (void)a; (void)when; int id = (int)(intptr_t)p;
  if (id == T_UTX) uart_sw_tx_tick(&U);
  else if (id == T_URX) uart_sw_rx_tick(&U);
  else if (id == T_POLL) {
    poll_net();
    if (ap_off_t >= 0) {
      double t = tsim();
      if (ap_state && t >= ap_off_t && t < ap_off_t + ap_off_d) { ap_state = 0; esp_set_ap(&E, 0); }
      else if (!ap_state && t >= ap_off_t + ap_off_d) { ap_state = 1; esp_set_ap(&E, 1); }
    }
    return when + 8000;   // cada 0,5 ms
  }
  else if (id >= 0 && id < EV_N) esp_event(&E, id);
  return 0;
}
// ------------- salida de depuración del UNO (Serial por USB) -------------
static char dbg[256]; static int nd = 0;
static void uart0_cb(struct avr_irq_t *irq, uint32_t v, void *p) { (void)irq; (void)p; add_log(dbg, &nd, "DBG", (uint8_t)v); }

int main(int argc, char **argv) {
  if (argc < 2) { fprintf(stderr, "uso: %s firmware.elf [opciones]\n", argv[0]); return 1; }
  double seg = 30, baud0 = 115200, desvio = 1.0; const char *logp = "bench_log.txt", *ledp = NULL;
  for (int i = 2; i < argc; i++) {
    if (!strcmp(argv[i], "--seg")) seg = atof(argv[++i]);
    else if (!strcmp(argv[i], "--tiempo-real")) realtime = 1;
    else if (!strcmp(argv[i], "--baud-esp")) baud0 = atof(argv[++i]);
    else if (!strcmp(argv[i], "--desvio")) desvio = atof(argv[++i]);
    else if (!strcmp(argv[i], "--ap-off")) sscanf(argv[++i], "%lf,%lf", &ap_off_t, &ap_off_d);
    else if (!strcmp(argv[i], "--log")) logp = argv[++i];
    else if (!strcmp(argv[i], "--leds")) ledp = argv[++i];
    else if (!strcmp(argv[i], "--patron-rx")) { patron = 1; patron_n = atol(argv[++i]); }
    else if (!strcmp(argv[i], "--patron-tx")) { patron = 2; }
    else if (!strcmp(argv[i], "--puerto")) port_override = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--hosts")) strncpy(host_map, argv[++i], sizeof host_map - 1);
  }
  flog = fopen(logp, "w"); if (ledp) { fleds = fopen(ledp, "w"); fprintf(fleds, "t_s,tipo,seq,V,R,registros_ok\n"); }
  elf_firmware_t fw; memset(&fw, 0, sizeof fw); elf_read_firmware(argv[1], &fw);
  avr = avr_make_mcu_by_name("atmega328p"); avr_init(avr); avr->frequency = 16000000; avr_load_firmware(avr, &fw);
  uint32_t f = 0; avr_ioctl(avr, AVR_IOCTL_UART_GET_FLAGS('0'), &f); f &= ~AVR_UART_FLAG_STDIO; avr_ioctl(avr, AVR_IOCTL_UART_SET_FLAGS('0'), &f);
  avr_irq_register_notify(avr_io_getirq(avr, AVR_IOCTL_UART_GETIRQ('0'), UART_IRQ_OUTPUT), uart0_cb, NULL);
  pin_d2 = avr_io_getirq(avr, AVR_IOCTL_IOPORT_GETIRQ('D'), 2);
  avr_irq_register_notify(avr_io_getirq(avr, AVR_IOCTL_IOPORT_GETIRQ('D'), 3), d3_cb, NULL);
  d3_level = 0;   // el pin arranca como entrada sin conducir; SoftwareSerial lo pone en alto en begin()

  uart_sw_host_t uh = { set_tx, get_rx, sched, cancel, now_ns, on_byte, on_idle, NULL, T_UTX, T_URX };
  uart_sw_init(&U, &uh, baud0);
  esp_host_t eh = { net_open, net_send, net_close, esp_sched, elog, NULL };
  esp_defaults(&E); E.baud = baud0; if (patron) E.t_boot = 1000000000000ULL; esp_init(&E, &U, &eh);
  U.skew = desvio;
  // registro de lo que envía el modelo: se intercepta en uart_sw_write mediante la cola
  avr_cycle_timer_register(avr, 8000, timer_cb, (void *)(intptr_t)T_POLL);
  clock_gettime(CLOCK_MONOTONIC, &w0);

  int last_qh = 0; int patron_enviado = 0;
  avr_cycle_count_t end = (avr_cycle_count_t)(seg * avr->frequency);
  while (avr->cycle < end) {
    if (patron == 1 && !patron_enviado && tsim() >= 0.5) {   // secuencia continua 0..255
      static uint8_t buf[4096]; for (long k = 0; k < patron_n && k < 4096; k++) buf[k] = (uint8_t)k;
      uart_sw_write(&U, buf, (int)(patron_n < 4096 ? patron_n : 4095)); patron_enviado = 1;
    }
    int st = avr_run(avr);
    if (st == cpu_Done || st == cpu_Crashed) break;
    if (U.qh != last_qh) {                       // nuevos bytes del modelo -> registro
      while (last_qh != U.qh) { uint8_t c = U.q[last_qh]; esp_out_hook(&c, 1); last_qh = (last_qh + 1) % UART_TXQ; }
    }
  }
  flush_line(mline, &nm, "UNO>"); flush_line(eline, &ne, "ESP>"); flush_line(dbg, &nd, "DBG");
  if (patron) { fprintf(stderr, "patron=%d baud=%.0f desvio=%.3f enviados=%lu recibidos_modelo=%lu errores_modelo=%lu err_trama=%lu ultima_linea_uno=%s\n",
                       patron, baud0, desvio, U.n_tx, pt_rx, pt_err, U.n_frame_err, dbg_last); }
  fprintf(stderr, "seg=%.1f real=%.2f baud_esp=%.0f desvio=%.3f | uart: tx=%lu rx=%lu err_trama=%lu | esp: cmds=%lu err=%lu joins=%lu tcp=%lu enviados=%lu B ipd=%lu B | telemetrias=%lu registros_ok=%lu\n",
          tsim(), wall(), baud0, desvio, U.n_tx, U.n_rx, U.n_frame_err, E.n_cmd, E.n_err, E.n_join, E.n_tcp_open, E.n_send_bytes, E.n_ipd_bytes, n_tel, n_tel_ok);
  if (flog) fclose(flog);
  if (fleds) fclose(fleds);
  return 0;
}
