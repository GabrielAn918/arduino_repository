# run <elf> <etiqueta> <seg> <puerto> [args del servidor...]
run() {
  local elf=$1 tag=$2 seg=$3 port=$4; shift 4; local D=../datos/sim/$tag; mkdir -p $D
  python3 servidor_iot.py --puerto $port --csv $D/servidor.csv "$@" & local sp=$!; sleep 0.5
  timeout $((seg*3+60)) ./bench_wifi $elf --seg $seg --tiempo-real --puerto $port --log $D/linea.txt --leds $D/oraculo.csv ${BENCH_ARGS:-} 2> $D/resumen.txt
  kill $sp; wait $sp 2>/dev/null; echo "$tag: $(grep -v Loaded $D/resumen.txt)"
}
