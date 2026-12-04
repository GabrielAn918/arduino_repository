#!/usr/bin/env python3
"""Servidor TCP de la aplicación IoT (Entrega final).

Escucha en el puerto 5000, registra cada línea recibida del Arduino con su hora
y responde ACK,<seq> a cada telemetría. Opcionalmente ejecuta un guion de
pruebas: envía comandos uno a uno (esperando la respuesta), envía ráfagas sin
esperar o cierra la conexión para probar la reconexión.

Uso: servidor_iot.py --csv salida.csv [--cmds V1,R1,...] [--cmd-cada 1.0]
                     [--rafaga K --rafaga-en T] [--cerrar-en T] [--puerto 5000]
"""
import argparse, asyncio, csv, random, time

ap = argparse.ArgumentParser()
ap.add_argument('--puerto', type=int, default=5000)
ap.add_argument('--csv', required=True)
ap.add_argument('--cmds', default='')
ap.add_argument('--cmd-cada', type=float, default=1.0)
ap.add_argument('--cmd-inicio', type=float, default=3.0)
ap.add_argument('--rafaga', type=int, default=0)
ap.add_argument('--rafaga-en', type=float, default=5.0)
ap.add_argument('--cerrar-en', type=float, default=-1)
ap.add_argument('--sin-ack', action='store_true')
ap.add_argument('--aleatorio', type=int, default=0, help='N comandos aleatorios sin esperar respuesta')
ap.add_argument('--semilla', type=int, default=7)
ap.add_argument('--pausa-min', type=float, default=0.2)
ap.add_argument('--pausa-max', type=float, default=1.5)
a = ap.parse_args()

t0 = time.monotonic()
f = open(a.csv, 'w', newline=''); w = csv.writer(f)
w.writerow(['t_s', 'conexion', 'sentido', 'linea'])
def reg(cid, sentido, linea):
    w.writerow([f'{time.monotonic() - t0:.6f}', cid, sentido, linea]); f.flush()

n_con = 0
async def atender(r, wr):
    global n_con
    n_con += 1; cid = n_con
    peer = wr.get_extra_info('peername'); reg(cid, 'info', f'conexion desde {peer[0]}:{peer[1]}')
    tc = time.monotonic()
    def enviar(s):
        wr.write((s + '\n').encode()); reg(cid, 'srv>', s)
    async def guion():
        try:
            if a.cmds:
                await asyncio.sleep(a.cmd_inicio)
                for c in a.cmds.split(','):
                    enviar(c); await wr.drain(); await asyncio.sleep(a.cmd_cada)
            if a.aleatorio:
                rnd = random.Random(a.semilla)
                await asyncio.sleep(a.cmd_inicio)
                for i in range(a.aleatorio):
                    r = rnd.random()
                    if r < 0.55: c = rnd.choice(['V1', 'V0', 'R1', 'R0', 'ALL1', 'ALL0', 'PING', 'STATUS'])
                    elif r < 0.80: c = f"{rnd.choice('VR')}={rnd.randint(0, 255)}"
                    elif r < 0.88: c = f"{rnd.choice('VR')}={rnd.randint(256, 999)}"
                    elif r < 0.94: c = rnd.choice(['v1', 'r0', 'all1'])
                    else: c = ''.join(rnd.choice('ABCDEFGHIJKLMNOPQRSTUVWXYZ') for _ in range(rnd.randint(2, 6)))
                    enviar(c); await wr.drain()
                    await asyncio.sleep(rnd.uniform(a.pausa_min, a.pausa_max))
            if a.rafaga:
                await asyncio.sleep(max(0, a.rafaga_en - (time.monotonic() - tc)))
                for i in range(a.rafaga):
                    enviar(['V1', 'R1', 'V0', 'R0'][i % 4])
                await wr.drain()
            if a.cerrar_en >= 0 and cid == 1:
                await asyncio.sleep(max(0, a.cerrar_en - (time.monotonic() - tc)))
                reg(cid, 'info', 'servidor cierra la conexion'); wr.close()
        except (ConnectionError, asyncio.CancelledError):
            pass
    tarea = asyncio.create_task(guion())
    try:
        while True:
            linea = await r.readline()
            if not linea: break
            s = linea.decode(errors='replace').rstrip('\r\n'); reg(cid, 'ard>', s)
            if s.startswith('T,') and not a.sin_ack:
                enviar('ACK,' + s.split(',')[1]); await wr.drain()
    except ConnectionError:
        pass
    reg(cid, 'info', 'conexion cerrada'); tarea.cancel()

async def main():
    srv = await asyncio.start_server(atender, '0.0.0.0', a.puerto)
    reg(0, 'info', f'escuchando en el puerto {a.puerto}')
    async with srv: await srv.serve_forever()
asyncio.run(main())
