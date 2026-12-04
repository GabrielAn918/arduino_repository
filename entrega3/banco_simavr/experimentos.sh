#!/usr/bin/env bash
# Reproduce todos los experimentos del banco simavr de la Entrega final.
# Requisitos: simavr libsimavr-dev gcc-avr avr-libc python3 tcpdump (la captura necesita permisos de administrador)
# Ejecutar desde entrega3/banco_simavr/   (tarda unos 12 minutos: las corridas van en tiempo real)
set -u
cd "$(dirname "$0")"; source run.sh
C=../../scripts/compilar_firmware.sh; FW=../firmware/wifi_iot/wifi_iot.ino; mkdir -p ../build
gcc -O2 -o bench_wifi bench_wifi.c -lsimavr
# variantes del firmware: modo de recepción (pasivo 1/activo 0) x espera de silencio (1/0)
for v in "p1s1 1 1" "p0s1 0 1" "p0s0 0 0" "p1s0 1 0"; do set -- $v; $C $FW ../build/wifi_$1.elf -DMODO_RX_PASIVO=$2 -DESPERA_SILENCIO=$3; done
cp ../build/wifi_p1s1.elf ../build/wifi_b9600.elf
for b in 19200 38400 57600 115200; do $C $FW ../build/wifi_b$b.elf -DBAUD_ESP=${b}UL; done
OUT=../datos/sim; rm -rf $OUT; mkdir -p $OUT
# 1) velocidad de la SoftwareSerial (firmware completo, modo pasivo)
for b in 9600 19200 38400 57600 115200; do run ../build/wifi_b$b.elf baud_$b 70 $((5000+RANDOM%900)) --aleatorio 80 --semilla 5 --pausa-min 0.1 --pausa-max 0.9 & done; wait
# 2) modo de recepción x espera de silencio (250 comandos aleatorios sin esperar respuesta)
for v in p0s0 p0s1 p1s0 p1s1; do run ../build/wifi_$v.elf estres_${v}_s23 130 $((5000+RANDOM%900)) --aleatorio 250 --semilla 23 --pausa-min 0.05 --pausa-max 0.8 & done; wait
for s in 31 47; do for v in p0s1 p1s1; do run ../build/wifi_$v.elf estres_${v}_s$s 130 $((5000+RANDOM%900)) --aleatorio 250 --semilla $s --pausa-min 0.05 --pausa-max 0.8 & done; done; wait
# 3) ráfagas
for K in 5 10 20 40 80; do for v in p0s1 p1s1; do run ../build/wifi_$v.elf rafaga_${v}_K$K 25 $((5000+RANDOM%900)) --rafaga $K --rafaga-en 4 & done; wait; done
# 4) fallos de red
BENCH_ARGS="--ap-off 20,10" run ../build/wifi_p1s1.elf fallo_wifi 60 $((5000+RANDOM%900)) --cmds ALL1 --cmd-inicio 2 &
run ../build/wifi_p1s1.elf fallo_tcp 40 $((5000+RANDOM%900)) --cmds ALL1 --cmd-inicio 2 --cerrar-en 12 &
wait
# 5) captura del tráfico TCP/IP real (corrida nominal)
P=$((5000+RANDOM%900)); mkdir -p $OUT/captura
tcpdump -i lo -U -w $OUT/captura/trafico.pcap "tcp port $P" 2>/dev/null & TD=$!; sleep 1
run ../build/wifi_p1s1.elf captura 40 $P --aleatorio 15 --semilla 3 --pausa-min 0.5 --pausa-max 1.5
sleep 1; kill $TD; wait $TD 2>/dev/null
tcpdump -nn -tt -r $OUT/captura/trafico.pcap > $OUT/captura/trafico.txt 2>/dev/null
tcpdump -nn -tt -A -r $OUT/captura/trafico.pcap > $OUT/captura/trafico_ascii.txt 2>/dev/null
echo FIN
