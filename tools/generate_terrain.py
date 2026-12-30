"""Turns OpenStreetMap ways into data.blood.

usage: generate_terrain.py WAYS.json data.blood
WAYS.json: Overpass `out tags geom` for ways with piste:type or aerialway in EPSG:25832 401500,6800300,405100,6803900
Run generate_relief.py afterwards: it grooms the snow along these pistes.
"""
import json, math, sys
osm, out = sys.argv[1:3]
W, H = 180, 180; CELL = 20.0; X0, Y0 = 401500.0, 6800300.0   # south-west corner
def utm(lat, lon):
    a=6378137.0;f=1/298.257222101;k0=.9996;e2=f*(2-f);ep=e2/(1-e2)
    p=math.radians(lat);l=math.radians(lon-9)
    N=a/math.sqrt(1-e2*math.sin(p)**2);T=math.tan(p)**2;C=ep*math.cos(p)**2;A=math.cos(p)*l
    M=a*((1-e2/4-3*e2**2/64-5*e2**3/256)*p-(3*e2/8+3*e2**2/32+45*e2**3/1024)*math.sin(2*p)+(15*e2**2/256+45*e2**3/1024)*math.sin(4*p)-(35*e2**3/3072)*math.sin(6*p))
    return (k0*N*(A+(1-T+C)*A**3/6+(5-18*T+T*T+72*C-58*ep)*A**5/120)+500000 - X0,
            k0*(M+N*math.tan(p)*(A*A/2+(5-T+9*C+4*C*C)*A**4/24+(61-58*T+T*T+600*C-330*ep)*A**6/720)) - Y0)
ways = json.load(open(osm))['elements']
NAMES = {1120033173: 'Panoramaløypa'}   # unnamed in OpenStreetMap; described on sognskisenter.no
runs = []; lifts = []
for e in ways:
    t = e.get('tags', {}); geo = e.get('geometry')
    if not geo: continue
    pts = [utm(p['lat'], p['lon']) for p in geo]
    if t.get('piste:type') == 'downhill' : dst = runs
    elif t.get('aerialway') == 'drag_lift': dst = lifts
    else: continue
    if not all(0 < x < W*CELL and 0 < y < H*CELL for x, y in pts): print('outside', e['id']); continue
    L = sum(math.dist(p, q) for p, q in zip(pts, pts[1:]))
    dst.append((e['id'], NAMES.get(e['id'], t.get('name', '')), t.get('piste:difficulty', ''), pts))
    print(e['id'], t.get('name'), t.get('piste:difficulty'), 'len %.0f' % L)
with open(out, 'w') as f:
    f.write('/// Generated resort: pistes and lifts (c) OpenStreetMap contributors (ODbL).\nnamespace freeski.data\n\n')
    f.write(f'pub const WIDE: u64 = {W}\npub const DEEP: u64 = {H}\npub const CELL: f32 = {CELL}\n\n')
    f.write('@derive(Copy, Eq, Show)\npub enum Grade { Green, Blue, Red, Black }\n\n')
    f.write('/// A piste or lift: `count` points starting at `first` in the matching point table.\npub struct Way { pub name: str, pub grade: Grade, pub first: u64, pub count: u64 }\n\n')
    G = {'novice':'Green','easy':'Green','intermediate':'Blue','advanced':'Red','expert':'Black','':'Green'}
    for label, src in (('RUN', runs), ('LIFT', lifts)):
        flat = [p for w in src for p in w[3]]; n = 0; rows = ''
        for _, name, d, pts in src:
            rows += f'    Way {{ name: "{name}", grade: .{G[d]}, first: {n}, count: {len(pts)} }},\n'; n += len(pts)
        f.write(f'pub const {label}S: [Way; {len(src)}] = [\n{rows}]\n\n')
        f.write(f'/// East and north metres from the terrain\'s south-west corner.\npub const {label}_POINTS: [(f32, f32); {len(flat)}] = [\n' + ''.join(f'    ({x:.1f}, {y:.1f}),\n' for x, y in flat) + ']\n\n')
