/*
  Prueba de la SoftwareSerial a nivel de byte (Entrega final)
  Autor: Gabriel Andres Castillo Garcia
  MODO_TX=0: el modelo del ESP-01 envia una secuencia 0,1,2,...,255,0,... sin pausas
             y el UNO cuenta los bytes recibidos y los que no siguen la secuencia.
  MODO_TX=1: el UNO envia la secuencia y el banco la verifica del otro lado.
  Cada 500 ms se informa por el puerto serie USB: rx, err y desbordes del bufer.
*/
#include <SoftwareSerial.h>
#ifndef BAUD
#define BAUD 9600
#endif
#ifndef MODO_TX
#define MODO_TX 0
#endif
#ifndef NTX
#define NTX 2000
#endif
SoftwareSerial esp(2, 3);
uint8_t esperado = 0; unsigned long n = 0, err = 0, ovf = 0, t = 0, k = 0;
void setup() { Serial.begin(115200); esp.begin(BAUD); }
void loop() {
#if MODO_TX
  if (k < NTX && millis() > 200) { esp.write((uint8_t)k); k++; }
#else
  while (esp.available()) { uint8_t c = esp.read(); if (c != esperado) err++; esperado = c + 1; n++; }
  if (esp.overflow()) ovf++;
#endif
  if (millis() - t >= 500) {
    t = millis();
    Serial.print(F("rx=")); Serial.print(n); Serial.print(F(" err=")); Serial.print(err);
    Serial.print(F(" ovf=")); Serial.print(ovf); Serial.print(F(" tx=")); Serial.println(k);
  }
}
