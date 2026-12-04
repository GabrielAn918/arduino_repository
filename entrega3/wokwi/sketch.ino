/*
  ============================================================================
  Entrega final - Arduino UNO + ESP8266 (ESP-01) por Wi-Fi
  Internet de las cosas - Politecnico Grancolombiano
  Autor: Gabriel Andres Castillo Garcia
  ============================================================================
  Arquitectura
    Sensor (A0) y LED --> Arduino UNO --SoftwareSerial 9600 8N1--> ESP-01
    --802.11 b/g/n--> punto de acceso --TCP/IP--> servidor (puerto 5000)
  Conexiones (Fig. 3 de la guia)
    ESP-01 TX     -> D2 (RX por software del UNO)
    ESP-01 RX     <- D3 (TX por software) [en placa real: divisor 1 kOhm / 2 kOhm, 3,3 V]
    ESP-01 VCC, CH_PD -> 3,3 V          [en placa real: regulador de 3,3 V aparte]
    Potenciometro -> A0 (sensor simulado)
    LED verde <- D5 (PWM) + 220 Ohm ; LED rojo <- D6 (PWM) + 220 Ohm
    LED integrado D13: encendido = en linea con el servidor
  Protocolo de aplicacion (lineas de texto terminadas en \n sobre TCP)
    Arduino -> servidor:  T,<seq>,<a0>,<brilloV>,<brilloR>     telemetria cada PERIODO_MS
                          OK V=<n> R=<n>  |  ERR <motivo>      respuesta a un comando
    Servidor -> Arduino:  ACK,<seq>   confirmacion (opcional) de una telemetria
                          V1 V0 R1 R0 V=n R=n ALL1 ALL0 STATUS PING  (mismos de la Entrega 2)
  Envio con parada y espera: cada AT+CIPSEND espera "SEND OK" antes del siguiente.
  Seguridad funcional: al perder el Wi-Fi o la conexion TCP los LED se apagan
  y el programa se reconecta solo.
  Nota: SoftwareSerial no transmite y recibe a la vez y su bufer es de 64 bytes;
  por eso el ESP-01 se pasa de 115200 (fabrica) a 9600 baudios al arrancar y se
  usa el modo de recepcion pasivo (AT+CIPRECVMODE=1): los datos que llegan por
  TCP se quedan en el ESP-01 hasta que el UNO los pide con AT+CIPRECVDATA, asi
  nada llega por la linea serie mientras el UNO esta transmitiendo.
  ============================================================================
*/
#include <SoftwareSerial.h>

const uint8_t PIN_ESP_RX = 2, PIN_ESP_TX = 3, LED_V = 5, LED_R = 6, PIN_SENSOR = A0;

#ifndef BAUD_ESP
#define BAUD_ESP 9600UL            // velocidad de trabajo con el ESP-01
#endif
#define BAUD_FABRICA 115200UL       // velocidad de fabrica del firmware AT
#ifndef PERIODO_MS
#define PERIODO_MS 2000UL           // periodo de la telemetria
#endif
#ifndef SSID_WIFI
#define SSID_WIFI "LAB-IOT"
#endif
#ifndef CLAVE_WIFI
#define CLAVE_WIFI "poli2026"
#endif
#ifndef SERVIDOR
#define SERVIDOR "iot-poli.local"
#endif
#ifndef MODO_RX_PASIVO
#define MODO_RX_PASIVO 1            // 1: el ESP guarda los datos hasta que el UNO los pide
#endif
#ifndef PERIODO_SONDEO_MS
#define PERIODO_SONDEO_MS 300UL     // consulta periodica de datos pendientes (modo pasivo)
#endif
#ifndef ESPERA_SILENCIO
#define ESPERA_SILENCIO 1           // escuchar antes de transmitir (linea en reposo)
#endif
#ifndef PUERTO
#define PUERTO 5000
#endif
#define TXT_(x) #x
#define TXT(x) TXT_(x)

SoftwareSerial esp(PIN_ESP_RX, PIN_ESP_TX);

// ---------------- estado ----------------
enum Estado : uint8_t { E_MODULO, E_WIFI, E_TCP, E_LINEA };
Estado estado = E_MODULO;
uint8_t brilloV = 0, brilloR = 0;
unsigned long seq = 0, tUltimoEnvio = 0, tReintento = 0;
unsigned long nEnv = 0, nFallo = 0, nAck = 0, nCmd = 0, nReconTcp = 0, nReconWifi = 0;
unsigned long tSeq[4]; unsigned long nSeq[4];   // para medir ida y vuelta (RTT) con ACK

// ---------------- analizador de la salida del ESP ----------------
enum : uint8_t { F_OK = 1, F_ERROR = 2, F_PROMPT = 4, F_SENDOK = 8, F_SENDFAIL = 16, F_CONNECT = 32, F_READY = 64 };
volatile uint8_t flags = 0;
char lin[64]; uint8_t nlin = 0;      // linea en curso del ESP
int ipdRestan = 0;                   // bytes de datos pendientes de un +IPD
char cmd[32]; uint8_t ncmd = 0; bool desborde = false;   // linea de comando del servidor
#define NRESP 8
char resp[NRESP][32]; uint8_t rH = 0, rT = 0;            // respuestas pendientes de enviar
uint8_t entrada[64]; uint8_t nEnt = 0;                   // datos TCP recibidos aun sin procesar
unsigned long nDesbEnt = 0;                              // bytes perdidos por bufer lleno
unsigned long nSinPrompt = 0;                            // envios sin ver el aviso ">"
char ip[16] = "-";
bool wifiArriba = false, tcpArriba = false;
bool hayDatos = false; unsigned long tSondeo = 0; int8_t statusMod = -1;

void encolarResp(const char *s) {
  uint8_t sig = (rH + 1) % NRESP;
  if (sig == rT) return;                       // cola llena: se descarta
  strncpy(resp[rH], s, sizeof resp[0] - 1); resp[rH][sizeof resp[0] - 1] = 0; rH = sig;
}
void aplicarLeds() { analogWrite(LED_V, brilloV); analogWrite(LED_R, brilloR); }
void estadoSeguro() { brilloV = brilloR = 0; aplicarLeds(); digitalWrite(LED_BUILTIN, LOW); }

bool aByte(const char *s, uint8_t *v) {
  if (!*s) return false; int n = 0;
  for (; *s; s++) { if (*s < '0' || *s > '9') return false; n = n * 10 + (*s - '0'); if (n > 255) return false; }
  *v = (uint8_t)n; return true;
}
void respOk() { char b[24]; snprintf(b, sizeof b, "OK V=%u R=%u\n", brilloV, brilloR); encolarResp(b); }

// Comandos del servidor (mismo protocolo de la Entrega 2) + ACK de telemetria
void procesarCmd(char *c) {
  if (!strncmp(c, "ACK,", 4)) {
    unsigned long n = strtoul(c + 4, NULL, 10);
    for (uint8_t i = 0; i < 4; i++) if (nSeq[i] == n) {
      nAck++; Serial.print(F("ACK ")); Serial.print(n); Serial.print(F(" rtt_ms=")); Serial.println(millis() - tSeq[i]);
      nSeq[i] = 0;
    }
    return;
  }
  nCmd++;
  Serial.print(F("RX ")); Serial.println(c);
  for (char *p = c; *p; p++) *p = toupper(*p);
  uint8_t v;
  if (!strcmp(c, "V1")) { brilloV = 255; aplicarLeds(); respOk(); }
  else if (!strcmp(c, "V0")) { brilloV = 0; aplicarLeds(); respOk(); }
  else if (!strcmp(c, "R1")) { brilloR = 255; aplicarLeds(); respOk(); }
  else if (!strcmp(c, "R0")) { brilloR = 0; aplicarLeds(); respOk(); }
  else if (!strcmp(c, "ALL1")) { brilloV = brilloR = 255; aplicarLeds(); respOk(); }
  else if (!strcmp(c, "ALL0")) { brilloV = brilloR = 0; aplicarLeds(); respOk(); }
  else if (!strncmp(c, "V=", 2)) { if (aByte(c + 2, &v)) { brilloV = v; aplicarLeds(); respOk(); } else encolarResp("ERR valor 0..255\n"); }
  else if (!strncmp(c, "R=", 2)) { if (aByte(c + 2, &v)) { brilloR = v; aplicarLeds(); respOk(); } else encolarResp("ERR valor 0..255\n"); }
  else if (!strcmp(c, "PING")) encolarResp("PONG\n");
  else if (!strcmp(c, "STATUS")) { char b[32]; snprintf(b, sizeof b, "ST N=%lu P=%lu S=%lu\n", nEnv, nDesbEnt, nSinPrompt); encolarResp(b); }
  else encolarResp("ERR comando\n");
}
uint8_t colaLibre() { return (uint8_t)((rT + NRESP - rH - 1) % NRESP); }
void datoServidor(char c) {                  // byte de datos recibido por TCP: se guarda
  if (nEnt < sizeof entrada) entrada[nEnt++] = (uint8_t)c; else nDesbEnt++;
}
// Procesa las lineas guardadas solo mientras haya espacio para sus respuestas
// (control de flujo: en modo pasivo el resto espera en el ESP-01)
void procesarEntrada() {
  uint8_t i = 0;
  while (i < nEnt && colaLibre() > 0) {
    char c = (char)entrada[i++];
    if (c == '\r') continue;
    if (c == '\n') {
      if (desborde) encolarResp("ERR linea larga\n");
      else if (ncmd) { cmd[ncmd] = 0; procesarCmd(cmd); }
      ncmd = 0; desborde = false;
    } else if (ncmd < sizeof cmd - 1) cmd[ncmd++] = c; else desborde = true;
  }
  if (i) { memmove(entrada, entrada + i, nEnt - i); nEnt -= i; }
}
void lineaESP(char *l) {                     // linea completa del ESP-01
  if (!strcmp(l, "OK")) flags |= F_OK;
  else if (!strcmp(l, "ERROR") || !strcmp(l, "FAIL")) flags |= F_ERROR;
  else if (!strcmp(l, "SEND OK")) flags |= F_SENDOK;
  else if (!strcmp(l, "SEND FAIL")) flags |= F_SENDFAIL;
  else if (!strcmp(l, "CONNECT") || !strcmp(l, "ALREADY CONNECTED")) { flags |= F_CONNECT; tcpArriba = true; }
  else if (!strcmp(l, "CLOSED")) { if (tcpArriba) Serial.println(F("TCP cerrada")); tcpArriba = false; }
  else if (!strcmp(l, "WIFI GOT IP")) wifiArriba = true;
  else if (!strcmp(l, "WIFI DISCONNECT")) { if (wifiArriba) Serial.println(F("Wi-Fi perdido")); wifiArriba = false; tcpArriba = false; }
  else if (!strcmp(l, "ready")) flags |= F_READY;
  else if (!strncmp(l, "+IPD,", 5)) hayDatos = true;                       // aviso del modo pasivo
  else if (!strncmp(l, "+CIPRECVLEN:", 12)) hayDatos = atoi(l + 12) > 0;
  else if (!strncmp(l, "STATUS:", 7)) statusMod = atoi(l + 7);
  else if (!strncmp(l, "+CIFSR:STAIP,\"", 14)) { strncpy(ip, l + 14, sizeof ip - 1); ip[sizeof ip - 1] = 0; char *q = strchr(ip, '"'); if (q) *q = 0; }
}
void leerESP() {
  while (esp.available()) {
    char c = esp.read();
    if (ipdRestan > 0) { ipdRestan--; datoServidor(c); continue; }
    if (c == '>' && nlin == 0) { flags |= F_PROMPT; continue; }
    if (c == ':' && nlin >= 6 && !strncmp(lin, "+IPD,", 5)) {   // +IPD,<n>:<datos> (modo activo)
      lin[nlin] = 0; bool num = true; for (uint8_t i = 5; i < nlin; i++) if (lin[i] < '0' || lin[i] > '9') num = false;
      if (num) { ipdRestan = atoi(lin + 5); nlin = 0; continue; }
    }
    if (c == ',' && nlin >= 13 && !strncmp(lin, "+CIPRECVDATA:", 13)) {   // +CIPRECVDATA:<n>,<datos>
      lin[nlin] = 0; ipdRestan = atoi(lin + 13); nlin = 0; continue;
    }
    if (c == '\r') continue;
    if (c == '\n') { lin[nlin] = 0; if (nlin) lineaESP(lin); nlin = 0; continue; }
    if (nlin < sizeof lin - 1) lin[nlin++] = c;
  }
}
// SoftwareSerial no puede recibir mientras transmite: antes de hablar se espera
// a que la linea lleve 3 tiempos de caracter en silencio (maximo 50 ms).
void esperarSilencio() {
#if ESPERA_SILENCIO
  const unsigned long silencio = 30000000UL / BAUD_ESP;     // 3 caracteres de 10 bits (us)
  unsigned long t0 = millis(), tq = micros();
  while (millis() - t0 < 50) {
    if (esp.available() || digitalRead(PIN_ESP_RX) == LOW) { leerESP(); tq = micros(); }
    else if (micros() - tq >= silencio) break;
  }
#endif
}
// Espera alguna de las banderas indicadas; sigue atendiendo datos entrantes
uint8_t esperar(uint8_t mascara, unsigned long ms) {
  unsigned long t0 = millis();
  while (millis() - t0 < ms) { leerESP(); if (flags & mascara) return flags & mascara; }
  return 0;
}
uint8_t at(const char *c, uint8_t mascara, unsigned long ms) {
  esperarSilencio(); leerESP(); flags = 0;
  esp.print(c); esp.print(F("\r\n"));
  return esperar(mascara, ms);
}

// ---------------- envio con parada y espera ----------------
bool enviar(const char *s) {
  char c[24]; uint8_t n = strlen(s);
  snprintf(c, sizeof c, "AT+CIPSEND=%u", n);
  uint8_t r0 = at(c, F_PROMPT | F_ERROR, 500);
  if (r0 & F_ERROR) { nFallo++; return false; }
  // Si el aviso ">" se perdio (choque en la linea), el ESP-01 puede estar
  // esperando los datos: se envian igual. Si no lo estaba, los toma como un
  // comando invalido y responde ERROR, sin efectos secundarios.
  if (!(r0 & F_PROMPT)) nSinPrompt++;
  esperarSilencio(); flags = 0; esp.print(s);
  uint8_t r = esperar(F_SENDOK | F_SENDFAIL | F_ERROR, 3000);
  if (r & F_SENDOK) { nEnv++; return true; }
  nFallo++; return false;
}

// Modo pasivo: pide al ESP-01 solo los bytes que caben en el bufer de entrada
void leerDatos() {
  uint8_t libre = sizeof entrada - nEnt;
  if (libre < 16) return;                     // aun no hay espacio: los datos esperan en el ESP-01
  hayDatos = false;
  char c[24]; snprintf(c, sizeof c, "AT+CIPRECVDATA=%u", libre);
  at(c, F_OK | F_ERROR, 1000);
}
// Ante fallos de envio se consulta el estado real del modulo
void verificarEnlace() {
  statusMod = -1;
  at("AT+CIPSTATUS", F_OK | F_ERROR, 1000);
  if (statusMod == 3) { tcpArriba = true; wifiArriba = true; }
  else if (statusMod == 2 || statusMod == 4) { tcpArriba = false; wifiArriba = true; }
  else if (statusMod == 5) { tcpArriba = false; wifiArriba = false; }
}

// ---------------- arranque del modulo ----------------
bool iniciarModulo() {
  esp.begin(BAUD_ESP);
  for (uint8_t i = 0; i < 3; i++) if (at("AT", F_OK, 500) & F_OK) return true;
  // No responde: probablemente esta a 115200 (fabrica). Se le ordena bajar a BAUD_ESP.
  Serial.println(F("ESP a 115200: cambiando velocidad"));
  esp.begin(BAUD_FABRICA);
  esp.print(F("\r\n")); delay(20);           // cierra la linea con la basura de los intentos previos
  char c[40]; snprintf(c, sizeof c, "AT+UART_CUR=%lu,8,1,0,0\r\n", BAUD_ESP);
  esp.print(c); delay(50);
  esp.begin(BAUD_ESP);
  for (uint8_t i = 0; i < 3; i++) if (at("AT", F_OK, 500) & F_OK) return true;
  return false;
}

void setup() {
  pinMode(LED_V, OUTPUT); pinMode(LED_R, OUTPUT); pinMode(LED_BUILTIN, OUTPUT);
  estadoSeguro();
  Serial.begin(115200);
  Serial.println(F("Entrega final: Arduino UNO + ESP-01"));
}

void loop() {
  leerESP();
  unsigned long ahora = millis();
  switch (estado) {
    case E_MODULO:
      if (ahora < tReintento) break;
      if (iniciarModulo() && (at("ATE0", F_OK | F_ERROR, 1000) & F_OK) && (at("AT+CWMODE=1", F_OK | F_ERROR, 1000) & F_OK)
          && (at("AT+CIPMUX=0", F_OK | F_ERROR, 1000) & F_OK)
          && (at(MODO_RX_PASIVO ? "AT+CIPRECVMODE=1" : "AT+CIPRECVMODE=0", F_OK | F_ERROR, 1000) & F_OK)) {
        Serial.println(F("Modulo listo")); estado = E_WIFI;
      } else { Serial.println(F("Modulo sin respuesta")); tReintento = ahora + 3000; }
      break;
    case E_WIFI:
      if (ahora < tReintento) break;
      if (!wifiArriba) {
        Serial.print(F("Conectando a ")); Serial.println(F(SSID_WIFI));
        if (!(at("AT+CWJAP=\"" SSID_WIFI "\",\"" CLAVE_WIFI "\"", F_OK | F_ERROR, 20000) & F_OK)) {
          Serial.println(F("Wi-Fi: fallo")); tReintento = millis() + 5000; break;
        }
        wifiArriba = true;
      }
      at("AT+CIFSR", F_OK | F_ERROR, 2000);
      Serial.print(F("Wi-Fi OK, IP ")); Serial.println(ip);
      estado = E_TCP;
      break;
    case E_TCP:
      if (!wifiArriba) { estado = E_WIFI; break; }
      if (ahora < tReintento) break;
      if (at("AT+CIPSTART=\"TCP\",\"" SERVIDOR "\"," TXT(PUERTO), F_OK | F_ERROR, 5000) & F_OK || tcpArriba) {
        tcpArriba = true; Serial.println(F("TCP conectada a " SERVIDOR));
        digitalWrite(LED_BUILTIN, HIGH); estado = E_LINEA; tUltimoEnvio = millis() - PERIODO_MS;
      } else { Serial.println(F("TCP: fallo")); nReconTcp++; tReintento = millis() + 2000; }
      break;
    case E_LINEA:
      if (!wifiArriba || !tcpArriba) {                  // se perdio el enlace
        estadoSeguro();
        if (!wifiArriba) { nReconWifi++; estado = E_WIFI; } else { nReconTcp++; estado = E_TCP; }
        tReintento = millis() + 1000;
        break;
      }
      procesarEntrada();
      if (MODO_RX_PASIVO && (hayDatos || ahora - tSondeo >= PERIODO_SONDEO_MS) && sizeof entrada - nEnt >= 16) {
        tSondeo = ahora;
        if (!hayDatos) at("AT+CIPRECVLEN?", F_OK | F_ERROR, 1000);   // por si se perdio el aviso
        if (hayDatos) leerDatos();
        break;
      }
      if (rT != rH) { if (!enviar(resp[rT])) verificarEnlace(); rT = (rT + 1) % NRESP; break; }   // respuestas a comandos
      if (ahora - tUltimoEnvio >= PERIODO_MS) {
        tUltimoEnvio = ahora;
        char t[40]; seq++;
        snprintf(t, sizeof t, "T,%lu,%u,%u,%u\n", seq, analogRead(PIN_SENSOR), brilloV, brilloR);
        tSeq[seq & 3] = millis(); nSeq[seq & 3] = seq;
        if (enviar(t)) { Serial.print(F("TX ")); Serial.print(t); }
        else { Serial.println(F("TX fallo")); verificarEnlace(); }
      }
      break;
  }
}
