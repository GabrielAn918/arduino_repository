# Diagrama de bloques: sistema físico y su correspondencia en los dos simuladores
import os, matplotlib; matplotlib.use('Agg'); import matplotlib.pyplot as plt
from matplotlib.patches import FancyBboxPatch
plt.rcParams.update({'font.family': 'DejaVu Sans', 'savefig.dpi': 300})
B = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
F = B + '/fig' if os.path.isdir(B + '/fig') else B + '/figuras'
fig, ax = plt.subplots(figsize=(3.5, 3.55)); ax.set_xlim(0, 10); ax.set_ylim(0, 10.6); ax.axis('off')
def box(x, y, w, h, t, sub, fc):
    ax.add_patch(FancyBboxPatch((x, y), w, h, boxstyle='round,pad=0.02,rounding_size=0.15', fc=fc, ec='#52514e', lw=0.8))
    ax.text(x + w / 2, y + h * 0.68, t, ha='center', va='center', fontsize=5.4, weight='bold', color='#0b0b0b')
    ax.text(x + w / 2, y + h * 0.3, sub, ha='center', va='center', fontsize=4.4, color='#52514e')
def arrow(x1, y1, x2, y2, t, dy=0.3, dash=False, col='#2a78d6'):
    ax.annotate('', xy=(x2, y2), xytext=(x1, y1), arrowprops=dict(arrowstyle='<->', lw=0.9, color=col, ls='--' if dash else '-'))
    ax.text((x1 + x2) / 2, (y1 + y2) / 2 + dy, t, ha='center', va='bottom', fontsize=4.4, color=col)
W, H = 1.95, 1.75; X = [0.05, 2.7, 5.35, 8.0]
def fila(y, titulo, items, enlaces):
    ax.text(0.05, y + H + 0.25, titulo, fontsize=6.4, weight='bold', color='#0b0b0b')
    for x, (t, s, c) in zip(X, items): box(x, y, W, H, t, s, c)
    for i, (t, dash) in enumerate(enlaces):
        if t: arrow(X[i] + W, y + H / 2, X[i + 1], y + H / 2, t, dy=-1.25, dash=dash)
fila(7.75, 'Sistema físico', [('Arduino UNO', 'sensor A0, LED\nD5 y D6', '#e8f6f0'), ('ESP-01', 'ESP8266, firmware\nAT, 3,3 V', '#fdf0e9'),
     ('Punto de acceso', '802.11 b/g/n\nWPA2, DHCP', '#f3f1ec'), ('Servidor', 'TCP, puerto\n5000', '#eef4fc')],
     [('UART\nsoftware', False), ('Wi-Fi', True), ('TCP/IP', False)])
fila(4.4, 'Banco simavr (red TCP/IP real)', [('ATmega328P', 'emulado, mismo\nbinario', '#e8f6f0'), ('Modelo ESP-01', 'esp_at.h +\nuart_sw.h', '#fdf0e9'),
     ('Socket TCP', 'pila TCP/IP\ndel sistema', '#f3f1ec'), ('Servidor', 'servidor_iot.py\nregistro y ACK', '#eef4fc')],
     [('bits en\nD2/D3', False), ('API de\nsockets', False), ('TCP/IP\nreal', False)])
fila(1.05, 'Wokwi (navegador)', [('Arduino UNO', 'emulado, mismo\nfirmware', '#e8f6f0'), ('Chip esp01', 'mismo núcleo\n(Chips API)', '#fdf0e9'),
     ('', '', '#ffffff'), ('Monitor serie', 'hace de\nservidor', '#eef4fc')],
     [('bits en\nD2/D3', False), ('', False), ('', False)])
ax.patches[-2].set_visible(False)
ax.annotate('', xy=(X[3], 1.05 + H / 2), xytext=(X[1] + W, 1.05 + H / 2), arrowprops=dict(arrowstyle='<->', lw=0.9, color='#2a78d6'))
ax.text((X[1] + W + X[3]) / 2, 1.05 + H / 2 + 0.15, 'datos TCP modelados', ha='center', va='bottom', fontsize=4.4, color='#2a78d6')
ax.annotate('', xy=(X[1] + W / 2, 4.4), xytext=(X[1] + W / 2, 1.05 + H), arrowprops=dict(arrowstyle='-', lw=0.8, color='#eb6834', ls=':'))
ax.text(X[1] + W / 2 + 0.12, 3.45, 'mismo código C', fontsize=4.4, color='#eb6834')
ax.text(5, 0.25, 'La radio no se simula: el enlace 802.11 se modela con sus tiempos de asociación y DHCP.', ha='center', fontsize=4.5, color='#52514e', style='italic')
fig.tight_layout(pad=0.1); fig.savefig(F + '/fig_bloques.png'); print('ok')
