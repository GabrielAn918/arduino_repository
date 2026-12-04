#!/usr/bin/env bash
# Genera esp01.chip.c (archivo único para Wokwi) a partir del núcleo compartido con simavr
cd "$(dirname "$0")"
{ echo "// ARCHIVO GENERADO por build_chip.sh: núcleo compartido (modelo/uart_sw.h, modelo/esp_at.h) + anfitrión Wokwi"
  echo '#include <stdint.h>'; echo '#include <string.h>'; echo '#include <stdio.h>'; echo '#include <stdlib.h>'
  cat ../modelo/uart_sw.h; grep -v '#include "uart_sw.h"' ../modelo/esp_at.h; cat esp01_host.c; } > esp01.chip.c
wc -l esp01.chip.c
