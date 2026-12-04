# Análisis de datos - Entrega final (genera figuras y resumen_e3.json)
# Ejecutar desde la carpeta de la entrega: python3 analisis/analisis_e3.py
import json, re, os, sys, glob, numpy as np, pandas as pd, matplotlib, matplotlib.ticker
matplotlib.use('Agg'); import matplotlib.pyplot as plt
B = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
D = B + '/data' if os.path.isdir(B + '/data') else B + '/datos'
F = B + '/fig' if os.path.isdir(B + '/fig') else B + '/figuras'
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from verifica import verifica
plt.rcParams.update({'savefig.dpi': 300, 'font.family': 'DejaVu Sans', 'font.size': 8, 'axes.edgecolor': '#9a9994',
    'axes.labelcolor': '#0b0b0b', 'xtick.color': '#52514e', 'ytick.color': '#52514e', 'axes.grid': True,
    'grid.color': '#e6e5e1', 'grid.linewidth': 0.6, 'axes.spines.top': False, 'axes.spines.right': False})
C1, C2, C3, C4, GR = '#2a78d6', '#eb6834', '#1baf7a', '#eda100', '#9a9994'
S = {}
SIM = D + '/sim'

def resumen(tag):
    t = open(f'{SIM}/{tag}/resumen.txt', errors='replace').read()
    g = lambda k: int(re.search(k + r'=(\d+)', t).group(1))
    return dict(cmds_at=g('cmds'), err_trama=g('err_trama'), uart_tx=g(r'uart: tx'), uart_rx=g(r' rx'),
                tel=g('telemetrias'), reg_ok=g('registros_ok'), joins=g('joins'))
def dbg_times(tag, pat):
    out = []
    for l in open(f'{SIM}/{tag}/linea.txt', errors='replace'):
        m = re.match(r'\s*([\d.]+) (\S+)\s+(.*)', l)
        if m and re.search(pat, m.group(3)) and m.group(2) == 'DBG': out.append(float(m.group(1)))
    return out
def rtts(tag):
    return [int(x) for x in re.findall(r'DBG  ACK \d+ rtt_ms=(\d+)', open(f'{SIM}/{tag}/linea.txt', errors='replace').read())]

# ---------- 1. SoftwareSerial a nivel de byte
ss = pd.read_csv(D + '/ss/softwareserial_bytes.csv')
ss['error_pct'] = 100 * ((ss.enviados - ss.recibidos) + ss.fuera_de_secuencia) / ss.enviados
S['ss'] = ss.to_dict(orient='records')

# ---------- 2. Firmware completo por velocidad
bauds = [9600, 19200, 38400, 57600, 115200]; rows = []
for b in bauds:
    v = verifica(f'{SIM}/baud_{b}/servidor.csv'); r = resumen(f'baud_{b}')
    tc = dbg_times(f'baud_{b}', r'^TCP conectada'); rt = rtts(f'baud_{b}')
    rows.append(dict(baud=b, comandos=v['comandos'], correctas=v['correctas'], perdidos=v['perdidos'], telemetrias=v['telemetrias'],
        lat_med=v['lat_mediana_ms'], lat_p95=v['lat_p95_ms'], t_conexion=tc[0] if tc else None,
        rtt_med=float(np.median(rt)) if rt else None, err_trama=r['err_trama'], conectado=bool(tc)))
S['baud'] = rows

# ---------- 3. Modos de recepción (estrés)
modos = {'p0s0': 'Activo, sin espera', 'p0s1': 'Activo, con espera', 'p1s0': 'Pasivo, sin espera', 'p1s1': 'Pasivo, con espera'}
est = []
for tag in sorted(glob.glob(f'{SIM}/estres_*')):
    t = os.path.basename(tag); m = re.match(r'estres_(p\d s\d)_s(\d+)'.replace(' ', ''), t)
    v = verifica(f'{tag}/servidor.csv'); r = resumen(t); rt = rtts(t)
    est.append(dict(var=m.group(1), semilla=int(m.group(2)), comandos=v['comandos'], correctas=v['correctas'], perdidos=v['perdidos'],
        inesperadas=v['inesperadas'], lat_med=v['lat_mediana_ms'], lat_p95=v['lat_p95_ms'], cmds_at=r['cmds_at'],
        uart_bytes=r['uart_tx'] + r['uart_rx'], tel=r['tel'], reg_ok=r['reg_ok'], rtt_med=float(np.median(rt)) if rt else None))
est = pd.DataFrame(est); S['estres'] = est.to_dict(orient='records')
agg = est.groupby('var').agg(corridas=('semilla', 'count'), comandos=('comandos', 'sum'), perdidos=('perdidos', 'sum'),
    inesperadas=('inesperadas', 'sum'), lat_med=('lat_med', 'mean'), lat_p95=('lat_p95', 'mean'), cmds_at=('cmds_at', 'mean'),
    uart_bytes=('uart_bytes', 'mean')).reset_index()
agg['perdida_pct'] = 100 * agg.perdidos / agg.comandos
S['estres_agg'] = agg.to_dict(orient='records')

# ---------- 4. Ráfagas
raf = []
for tag in sorted(glob.glob(f'{SIM}/rafaga_*')):
    t = os.path.basename(tag); m = re.match(r'rafaga_(p\ds\d)_K(\d+)', t); v = verifica(f'{tag}/servidor.csv')
    raf.append(dict(var=m.group(1), K=int(m.group(2)), correctas=v['correctas'], perdidos=v['perdidos'], lat_med=v['lat_mediana_ms'], lat_p95=v['lat_p95_ms']))
raf = pd.DataFrame(raf).sort_values(['var', 'K']); S['rafagas'] = raf.to_dict(orient='records')

# ---------- 5. Fallos de red
def ev(tag):
    L = open(f'{SIM}/{tag}/linea.txt', errors='replace').read().split('\n'); out = []
    for l in L:
        m = re.match(r'\s*([\d.]+) (\S+)\s+(.*)', l)
        if m: out.append((float(m.group(1)), m.group(2), m.group(3)))
    return out
fw = ev('fallo_wifi')
t_perd = next(t for t, k, x in fw if k == 'DBG' and 'Wi-Fi perdido' in x)
t_ap_back = 30.0
t_recon = next(t for t, k, x in fw if k == 'DBG' and x.startswith('TCP conectada') and t > t_ap_back)
srv = pd.read_csv(f'{SIM}/fallo_wifi/servidor.csv'); tel = srv[(srv.sentido == 'ard>') & srv.linea.str.startswith('T,')]
ft = ev('fallo_tcp')
t_cierre = next(t for t, k, x in ft if k == 'DBG' and 'TCP cerrada' in x)
t_recon2 = next(t for t, k, x in ft if k == 'DBG' and x.startswith('TCP conectada') and t > t_cierre)
r_w = resumen('fallo_wifi'); r_t = resumen('fallo_tcp')
S['fallos'] = dict(wifi_deteccion_ms=1000 * (t_perd - 20.0), wifi_reconexion_s=t_recon - t_ap_back, wifi_corte_total_s=t_recon - 20.0,
    tcp_deteccion=t_cierre, tcp_reconexion_s=t_recon2 - t_cierre, wifi_reg_ok=f"{r_w['reg_ok']}/{r_w['tel']}", tcp_reg_ok=f"{r_t['reg_ok']}/{r_t['tel']}",
    wifi_joins=r_w['joins'])
# estado de los LED tras la pérdida: primera telemetría después de reconectar debe reportar 0,0 (estado seguro)
post = [l for t, k, l in fw if k == 'UNO>' and l.startswith('T,') and t > t_recon]
S['fallos']['primera_tel_tras_reconexion'] = post[0] if post else None
pre = [l for t, k, l in fw if k == 'UNO>' and l.startswith('T,') and t < 20.0]
S['fallos']['ultima_tel_antes'] = pre[-1] if pre else None

# ---------- 6. Arranque (secuencia AT, corrida nominal a 9600)
seq = []
for t, k, x in ev('baud_9600'):
    if k == 'UNO>' and x.startswith('AT'): seq.append((t, x))
    if k == 'DBG' and x.startswith('TCP conectada'): seq.append((t, '[TCP conectada]')); break
S['arranque'] = seq[:20]
S['arranque_hitos'] = {k: dbg_times('baud_9600', p)[0] for k, p in
    [('cambio_vel', 'ESP a 115200'), ('modulo', 'Modulo listo'), ('wifi', 'Wi-Fi OK'), ('tcp', 'TCP conectada')]}

# ---------- 7. Captura TCP/IP
cap = {}
if os.path.exists(D + '/sim/captura/trafico.txt'):
    L = open(D + '/sim/captura/trafico.txt').read().strip().split('\n')
    cap['paquetes'] = len(L)
    cap['syn'] = sum(1 for l in L if 'Flags [S]' in l); cap['fin'] = sum(1 for l in L if 'Flags [F' in l)
    lens = [int(m) for m in re.findall(r'length (\d+)', '\n'.join(L))]; cap['con_datos'] = sum(1 for x in lens if x > 0)
    cap['bytes_datos'] = sum(lens); cap['primeras'] = L[:6]
    v = verifica(D + '/sim/captura/servidor.csv'); cap['verifica'] = v
S['captura'] = cap

# ---------- Figura: velocidad de la SoftwareSerial (dos paneles)
fig, ax = plt.subplots(2, 1, figsize=(3.5, 3.9))
x = np.arange(len(bauds)); w = 0.26
for i, (d, col) in enumerate([(0.98, C1), (1.0, '#0b0b0b'), (1.02, C2)]):
    s = ss[(ss.sentido == 'ESP->UNO') & (np.isclose(ss.desvio, d))].set_index('baud').reindex(bauds)
    ax[0].bar(x + (i - 1) * w, s.error_pct, w * 0.9, color=col, label=f'reloj ESP {int(round((d - 1) * 100)):+d} %' if d != 1 else 'reloj exacto')
ax[0].set_xticks(x); ax[0].set_xticklabels([f'{b // 1000 if b >= 1000 else b}k' if b != 9600 else '9,6k' for b in bauds])
ax[0].set_xticklabels(['9600', '19 200', '38 400', '57 600', '115 200'], fontsize=7)
ax[0].set_ylabel('Bytes con error (%)\nESP-01 → UNO'); ax[0].legend(fontsize=6, frameon=False, loc='upper left')
ax[0].text(0.02, 0.48, 'De 9600 a 57 600 Bd: 0 %\nUNO → ESP-01: 0 % en\ntodas las velocidades', transform=ax[0].transAxes, fontsize=6, color='#52514e', va='top')
bd = pd.DataFrame(rows)
ax2 = ax[1]
lat = [r if r is not None else 0 for r in bd.lat_med]
bars = ax2.bar(x, lat, 0.55, color=[C3 if c else '#c8c7c2' for c in bd.conectado])
for i, r in bd.iterrows():
    ax2.text(i, (r.lat_med or 0) + 4, f"{r.correctas}/{r.comandos}" if r.conectado else 'sin\nconexión', ha='center', fontsize=6)
ax2.set_xticks(x); ax2.set_xticklabels(['9600', '19 200', '38 400', '57 600', '115 200'], fontsize=7)
ax2.set_ylabel('Latencia mediana\ncomando → respuesta (ms)'); ax2.set_xlabel('Velocidad de la SoftwareSerial (baudios)')
ax2.set_ylim(0, max(lat) * 1.35)
fig.tight_layout(); fig.savefig(F + '/fig_baudios.png'); plt.close()

# ---------- Figura: modo activo vs pasivo (estrés y ráfagas)
fig, ax = plt.subplots(2, 1, figsize=(3.5, 3.9))
order = ['p0s0', 'p0s1', 'p1s0', 'p1s1']; lab = ['Activo\nsin espera', 'Activo\ncon espera', 'Pasivo\nsin espera', 'Pasivo\ncon espera']
for i, v in enumerate(order):
    e = est[est['var'] == v]; pct = 100 * e.perdidos / e.comandos
    ax[0].bar(i, pct.mean(), 0.6, color=C2 if v.startswith('p0') else C1)
    if len(e) > 1: ax[0].errorbar(i, pct.mean(), yerr=[[pct.mean() - pct.min()], [pct.max() - pct.mean()]], color='#0b0b0b', capsize=2, lw=0.8)
    ax[0].text(i, pct.max() + 0.3, f"{int(e.perdidos.sum())}/{int(e.comandos.sum())}", ha='center', fontsize=6)
ax[0].set_xticks(range(4)); ax[0].set_xticklabels(lab, fontsize=6.5); ax[0].set_ylabel('Comandos perdidos (%)')
ax[0].set_ylim(0, max(4.5, 100 * (est.perdidos / est.comandos).max() * 1.3))
for v, col, name in [('p0s1', C2, 'modo activo (+IPD inmediato)'), ('p1s1', C1, 'modo pasivo (AT+CIPRECVDATA)')]:
    r = raf[raf['var'] == v]; ax[1].plot(r.K, 100 * r.perdidos / r.K, 'o-', color=col, ms=3, lw=1.2, label=name)
ax[1].set_xscale('log'); ax[1].set_xticks([5, 10, 20, 40, 80]); ax[1].set_xticklabels(['5', '10', '20', '40', '80'])
ax[1].xaxis.set_minor_formatter(matplotlib.ticker.NullFormatter()); ax[1].xaxis.set_minor_locator(matplotlib.ticker.NullLocator())
ax[1].set_xlabel('Comandos enviados en ráfaga por el servidor'); ax[1].set_ylabel('Comandos perdidos (%)')
ax[1].legend(fontsize=6, frameon=False, loc='upper left')
fig.tight_layout(); fig.savefig(F + '/fig_modos.png'); plt.close()

# ---------- Figura: recuperación ante la caída del punto de acceso
fig, ax = plt.subplots(figsize=(3.5, 1.9))
tt = []
for t, k, x in fw:
    if k == 'UNO>' and x.startswith('T,'): tt.append(t)
ax.axvspan(20, 30, color='#f3d9cc', lw=0)
ax.text(25, 1.12, 'punto de acceso\napagado', ha='center', fontsize=6, color='#8a3b17')
ax.vlines(tt, 0, 1, color=C1, lw=1.2)
ax.axvline(t_perd, color=C2, lw=0.8, ls='--'); ax.axvline(t_recon, color=C3, lw=0.8, ls='--')
ax.text(t_perd + 0.4, 0.62, 'LED en estado\nseguro (+' + f'{1000 * (t_perd - 20):.0f}' + ' ms)', fontsize=5.6, color=C2)
ax.text(t_recon + 0.5, 1.12, f'reconectado\n{t_recon - 30:.1f} s tras volver el AP'.replace('.', ','), fontsize=5.6, color=C3)
ax.set_ylim(0, 1.45); ax.set_yticks([]); ax.set_xlim(0, 60); ax.set_xlabel('Tiempo simulado (s)')
ax.set_title('Telemetrías entregadas al servidor (cada línea = 1 envío)', fontsize=7, loc='left', color='#52514e')
ax.grid(False); fig.tight_layout(); fig.savefig(F + '/fig_fallo_wifi.png'); plt.close()

json.dump(S, open(D + '/resumen_e3.json', 'w'), indent=1, ensure_ascii=False, default=float)
print('ok')
