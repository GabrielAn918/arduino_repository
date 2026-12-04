"""Verificación de extremo a extremo con el registro del servidor.

Reproduce el comportamiento esperado del Arduino (mismo protocolo de la
Entrega 2) sobre la secuencia de comandos enviada por el servidor y la compara,
en orden, con las respuestas recibidas. Un comando sin respuesta se considera
perdido (no se aplica al estado de referencia)."""
import csv, re, sys

def esperado(c, st):
    u = c.upper(); v, r = st
    if u == 'V1': v = 255
    elif u == 'V0': v = 0
    elif u == 'R1': r = 255
    elif u == 'R0': r = 0
    elif u == 'ALL1': v = r = 255
    elif u == 'ALL0': v = r = 0
    elif u == 'PING': return 'PONG', st
    elif u == 'STATUS': return 'ST', st
    elif u.startswith(('V=', 'R=')):
        x = u[2:]
        if not x.isdigit() or int(x) > 255: return 'ERR valor 0..255', st
        if u[0] == 'V': v = int(x)
        else: r = int(x)
    else: return 'ERR comando', st
    return f'OK V={v} R={r}', (v, r)

def coincide(exp, resp):
    return resp.startswith('ST ') if exp == 'ST' else resp == exp

def verifica(path, look=6):
    cmds, resps, tel, ack_srv, t_cmd = [], [], 0, 0, []
    for row in csv.DictReader(open(path)):
        l, s, t = row['linea'], row['sentido'], float(row['t_s'])
        if s == 'srv>':
            if l.startswith('ACK,'): ack_srv += 1
            else: cmds.append((t, l))
        elif s == 'ard>':
            if l.startswith('T,'): tel += 1
            else: resps.append((t, l))
    st = (0, 0); i = j = 0; ok = 0; perdidos = []; inesperadas = []; lat = []
    while j < len(resps):
        hallado = False
        for k in range(i, min(i + look, len(cmds))):
            e, nst = esperado(cmds[k][1], st)
            if coincide(e, resps[j][1]):
                perdidos += [c for _, c in cmds[i:k]]
                st = nst; ok += 1; lat.append(resps[j][0] - cmds[k][0]); i = k + 1; hallado = True; break
        if not hallado: inesperadas.append(resps[j][1])
        j += 1
    perdidos += [c for _, c in cmds[i:]]
    lat.sort()
    return dict(comandos=len(cmds), respuestas=len(resps), correctas=ok, perdidos=len(perdidos),
                inesperadas=len(inesperadas), telemetrias=tel, acks=ack_srv,
                lat_mediana_ms=round(1000 * lat[len(lat) // 2], 1) if lat else None,
                lat_p95_ms=round(1000 * lat[int(0.95 * (len(lat) - 1))], 1) if lat else None,
                ej_perdidos=perdidos[:6], ej_inesperadas=inesperadas[:4])

if __name__ == '__main__':
    for p in sys.argv[1:]: print(p, verifica(p))
