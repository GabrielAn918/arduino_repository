"""Resume los registros de Wokwi y los compara con la misma corrida en simavr (9600 baudios)."""
import json, os, re
B = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
D = B + '/data' if os.path.isdir(B + '/data') else B + '/datos'
L = open(D + '/wokwi/consola_chips_autoprueba.txt', encoding='utf-8').read()
resp = [(float(t), r, float(l)) for t, r, l in re.findall(r'\[\s*([\d.]+) s\] servidor: respuesta \'(.*?)\' en ([\d.]+) ms', L)]
rtt = [int(x) for x in re.findall(r'rtt_ms=(\d+)', L)]
res = re.search(r'RESUMEN prueba: comandos=(\d+) respuestas=(\d+) latencia media=([\d.]+) ms \(min ([\d.]+), max ([\d.]+)\) telemetrias=(\d+) ACK=(\d+) errores_trama=(\d+)', L)
wk_cmd = [(float(t), c) for t, c in re.findall(r'\[\s*([\d.]+) s\] ESP-01: CMD (.*)', L)]
wk_hitos = {k: float(re.search(r'\[\s*([\d.]+) s\] ' + p, L).group(1)) for k, p in
            [('ready', 'ESP-01: arranque'), ('modulo', 'Arduino: Modulo listo'), ('wifi', 'Arduino: Wi-Fi OK'), ('tcp', 'Arduino: TCP conectada'), ('tel1', 'Arduino: TX T,1')]}
# misma secuencia en simavr
SL = open(D + '/sim/baud_9600/linea.txt', encoding='utf-8', errors='replace').read()
sv_cmd = [(float(t), c) for t, c in re.findall(r'^\s*([\d.]+) MOD  CMD (.*)$', SL, re.M)]
pares = []
for (tw, cw), (ts, cs) in zip(wk_cmd[:14], sv_cmd[:14]):
    if cw == cs: pares.append((cw, ts, tw, round(1000 * (tw - ts), 3)))
out = dict(comandos=int(res.group(1)), respuestas=int(res.group(2)), lat_media=float(res.group(3)), lat_min=float(res.group(4)),
           lat_max=float(res.group(5)), telemetrias=int(res.group(6)), acks=int(res.group(7)), errores_trama=int(res.group(8)),
           respuestas_detalle=resp, rtt=rtt, rtt_mediana=sorted(rtt)[len(rtt) // 2], hitos=wk_hitos, comparacion_arranque=pares,
           max_dif_ms=max(abs(p[3]) for p in pares))
json.dump(out, open(D + '/wokwi/resumen_wokwi.json', 'w'), indent=1, ensure_ascii=False)
print({k: v for k, v in out.items() if k not in ('respuestas_detalle', 'comparacion_arranque', 'rtt')})
for p in pares: print(p)
