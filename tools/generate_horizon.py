"""Turns a coarse Kartverket DTM into horizon_data.blood, the land beyond the playable tile.

usage: generate_horizon.py FAR.tif horizon_data.blood
FAR.tif: WCS wcs.hoyde-dtm-nhm-25832, coverage nhm_dtm_topo_25832, EPSG:25832,
  BBOX=385300,6784100,421300,6820100 WIDTH=120 HEIGHT=120 FORMAT=GeoTIFF
"""
import struct, sys
N, CELL = 120, 300.0
LEFT, LOW = 385300 - 401500, 6784100 - 6800300   # relative to the playable tile's south-west corner
A = '0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz-_'
b = open(sys.argv[1], 'rb').read()
d = struct.unpack('<I', b[4:8])[0]
tags = {}
for i in range(struct.unpack('<H', b[d:d+2])[0]):
    t, ty, c, v = struct.unpack('<HHII', b[d+2+12*i:d+14+12*i]); tags[t] = (c, v)
tile = tags[322][1] if 322 in tags else N
c, v = tags[324]
offs = struct.unpack('<%dI' % c, b[v:v+4*c]) if c > 1 else (v,)
across = -(-N // tile)
def sample(r, c):
    o = offs[(r//tile)*across + c//tile] + 4*((r % tile)*tile + c % tile)
    z = struct.unpack('<f', b[o:o+4])[0]
    return z if 0 < z < 2500 else 0.0
rows = [[sample(N-1-r, c) for c in range(N)] for r in range(N)]
print('height', min(map(min, rows)), max(map(max, rows)))
def enc(z):
    q = min(4095, max(0, round(z*2))); return A[q >> 6] + A[q & 63]
with open(sys.argv[2], 'w') as f:
    f.write('/// Generated land around the resort: heights (c) Kartverket (CC BY 4.0).\nnamespace freeski.horizon_data\n\n')
    f.write(f'pub const SIDE: u64 = {N}\npub const CELL: f32 = {CELL}\npub const LEFT: f32 = {LEFT}.0\npub const LOW: f32 = {LOW}.0\n\n')
    f.write('/// One string per row from south to north, two base-64 digits per sample in half metres above the sea.\n')
    f.write(f'pub const HEIGHTS: [str; {N}] = [\n' + ''.join('    "' + ''.join(map(enc, r)) + '",\n' for r in rows) + ']\n')
