# Entrega final — Conectividad Wi-Fi con Arduino UNO y ESP8266 (ESP-01)

Circuito de la Figura 3 de la guía: ESP-01 conectado al Arduino UNO por D2 (RX) y D3 (TX) con
SoftwareSerial, alimentado a 3,3 V. Se agregan un potenciómetro en A0 (sensor) y los LED verde (D5) y
rojo (D6) de la Entrega 2. El Arduino se conecta a la red Wi-Fi con comandos AT, abre una conexión
TCP con un servidor (puerto 5000), envía telemetría cada 2 s y atiende comandos para los LED.

- **Artículo (IEEE):** [`articulo/`](articulo/)

## Por qué hay un modelo propio del ESP-01

La pieza ESP-01 de Wokwi (`board-esp-01`) no ejecutó firmware en nuestras pruebas (diciembre de 2026):
no respondió a ningún comando AT, ni en este circuito ni en el ejemplo oficial. Por eso se escribió un
modelo del firmware AT en C, independiente del simulador, que usan **los dos** simuladores:

| Archivo | Qué hace |
|---|---|
| `modelo/uart_sw.h` | UART 8N1 a nivel de bit (genera y muestrea cada bit; permite desajustar el reloj). |
| `modelo/esp_at.h` | Subconjunto de ESP-AT: `ready`, ATE0/1, AT+UART_CUR, CWMODE, CWJAP, CIFSR, CIPSTART, CIPSEND (`>`, `SEND OK`), recepción activa (`+IPD,n:datos`) y pasiva (AT+CIPRECVMODE/CIPRECVDATA/CIPRECVLEN), CIPSTATUS, caída y regreso del punto de acceso. |

## Estructura

| Carpeta | Contenido |
|---|---|
| `firmware/wifi_iot/` | Firmware del Arduino, documentado. Macros para las variantes: `BAUD_ESP`, `MODO_RX_PASIVO`, `ESPERA_SILENCIO`, `SERVIDOR`, `PUERTO`. |
| `firmware/ss_prueba/` | Programa de prueba de la SoftwareSerial a nivel de byte. |
| `wokwi/` | Proyecto de Wokwi: `sketch.ino`, `diagram.json`, `esp01.chip.c` y `esp01.chip.json` (el `.chip.c` se genera con `build_chip.sh` a partir de `modelo/` + `esp01_host.c`). |
| `banco_simavr/` | `bench_wifi.c` (banco simavr: UNO emulado + modelo + **sockets TCP reales**), `servidor_iot.py` (servidor de la aplicación), `experimentos.sh` y `ejecutar_ss.sh`. |
| `datos/sim/` | Una carpeta por corrida: `linea.txt` (línea serie con tiempo simulado), `servidor.csv` (registro del servidor), `oraculo.csv` (registros del microcontrolador en cada telemetría), `resumen.txt`. `captura/` tiene el tráfico TCP/IP real (`trafico.pcap`, abrir con Wireshark). |
| `datos/ss/` | Errores de la SoftwareSerial por velocidad y desajuste de reloj. |
| `datos/wokwi/` | Consola de chips y monitor serie de Wokwi (prueba automática y prueba a 115 200 baudios). |
| `analisis/` | `analisis_e3.py` (figuras y `resumen_e3.json`), `verifica.py` (verificación de extremo a extremo), `resumen_wokwi.py` (comparación Wokwi–simavr), `diagrama_bloques.py`. |

## Cómo reproducir

**1. Wokwi.** Cree un proyecto de Arduino UNO, reemplace `sketch.ino` y `diagram.json`, y agregue los
archivos `esp01.chip.c` y `esp01.chip.json` con esos nombres exactos. Pulse ▶:
- con `"servidorAuto": "1"` (por defecto) el chip hace de servidor automático: confirma cada telemetría y
  envía 12 comandos de prueba; el resumen aparece en la pestaña *Chips Console*;
- con `"servidorAuto": "0"` el **monitor serie es el servidor**: ahí llegan las telemetrías y lo que se
  escribe (`V1`, `R=128`, `STATUS`…) le llega al Arduino por TCP;
- los controles del chip apagan el punto de acceso Wi-Fi o el servidor durante la simulación.

**2. Banco simavr con red TCP/IP real** (Linux):
```bash
sudo apt install gcc-avr avr-libc simavr libsimavr-dev tcpdump
cd entrega3/banco_simavr
./ejecutar_ss.sh          # prueba de la SoftwareSerial a nivel de byte (1 min)
sudo ./experimentos.sh    # todas las corridas (~12 min, en tiempo real; sudo solo para tcpdump)
python3 ../analisis/analisis_e3.py
```
Corrida individual: en una terminal `python3 servidor_iot.py --csv srv.csv --cmds V1,R1,STATUS`, y en otra
`./bench_wifi ../build/wifi_p1s1.elf --seg 30 --tiempo-real --log linea.txt`.

## Resultados principales

| Prueba | Condición | Resultado |
|---|---|---|
| SoftwareSerial | 2000 bytes continuos, reloj exacto o ±2 % | 0 errores de 9600 a 57 600 Bd; a 115 200 Bd, 13–47 % de bytes con error al recibir |
| Firmware por velocidad | 80 comandos aleatorios | 80/80 de 9600 a 57 600 Bd; a 115 200 Bd no se conecta (igual en Wokwi) |
| Modo de recepción | 250 comandos por corrida sin esperar respuesta | activo: 3,1 % perdidos (23/750); pasivo: 0/1000 |
| Ráfagas | K comandos seguidos | activo pierde desde K = 20 (75 % con 80); pasivo: 0 pérdidas hasta 80 |
| Caída del punto de acceso | apagado de 10 s | LED en estado seguro en 34 ms; reconexión 4,4 s después de volver el AP |
| Wokwi vs. simavr | mismo firmware | diferencias < 0,5 ms en la secuencia de arranque |

## Notas para placa real

- El ESP-01 consume hasta unos 215 mA al transmitir; el pin de 3,3 V del UNO da solo 50 mA. Use un regulador de 3,3 V aparte.
- RX del ESP-01 es de 3,3 V: divisor 1 kΩ / 2 kΩ desde D3.
- La velocidad de fábrica es 115 200 Bd; el firmware la cambia a 9600 con AT+UART_CUR al arrancar.
