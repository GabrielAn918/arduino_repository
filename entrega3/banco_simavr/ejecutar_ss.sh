#!/usr/bin/env bash
# Prueba de la SoftwareSerial a nivel de byte: 2000 bytes continuos en cada sentido,
# a cinco velocidades y con el reloj del ESP-01 exacto o desviado +-2 %. Ejecutar desde entrega3/banco_simavr/
cd "$(dirname "$0")"; C=../../scripts/compilar_firmware.sh; mkdir -p ../build ../datos/ss
gcc -O2 -o bench_wifi bench_wifi.c -lsimavr
for b in 9600 19200 38400 57600 115200; do for m in 0 1; do $C ../firmware/ss_prueba/ss_prueba.ino ../build/ss_${m}_$b.elf -DBAUD=$b -DMODO_TX=$m >/dev/null; done; done
(echo "sentido,baud,desvio,enviados,recibidos,fuera_de_secuencia,desbordes"
for b in 9600 19200 38400 57600 115200; do for d in 0.98 1.0 1.02; do
  o=$(./bench_wifi ../build/ss_0_$b.elf --seg 3.5 --baud-esp $b --desvio $d --patron-rx 2000 --log /dev/null 2>&1 | grep patron)
  echo "ESP->UNO,$b,$d,2000,$(echo "$o" | sed -E 's/.*rx=([0-9]+) err=([0-9]+) ovf=([0-9]+).*/\1,\2,\3/')"
  o=$(./bench_wifi ../build/ss_1_$b.elf --seg 3.5 --baud-esp $b --desvio $d --patron-tx --log /dev/null 2>&1 | grep patron)
  echo "UNO->ESP,$b,$d,2000,$(echo "$o" | sed -E 's/.*recibidos_modelo=([0-9]+) errores_modelo=([0-9]+) err_trama=([0-9]+).*/\1,\2,\3/')"
done; done) | tee ../datos/ss/softwareserial_bytes.csv
