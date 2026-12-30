"""Turns Kartverket's laser-scanned ground and surface models into relief_data.blood.

usage: generate_relief.py TILES data.blood relief_data.blood
TILES: a folder with {dtm,dom}_{sw,se,nw,ne}.tif, each a quarter of BBOX=401500,6800300,405100,6803900
  from WCS wcs.hoyde-{dtm,dom}-nhm-25832, coverages nhm_dtm_topo_25832 and nhm_dom_25832,
  EPSG:25832 WIDTH=900 HEIGHT=900 FORMAT=GeoTIFF
data.blood: the output of generate_terrain.py, for the pistes that get groomed
"""
import math, re, struct, sys
from array import array
from itertools import accumulate

SIDE, CELL = 1800, 2.0
TREE = 4            # height samples along a tree cell
LOWEST_TREE = 2.5   # metres
A = '0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz-_'


def tile(path):
    b = open(path, 'rb').read()
    start = struct.unpack('<I', b[4:8])[0]
    tags = {}
    for i in range(struct.unpack('<H', b[start:start+2])[0]):
        at = start + 2 + 12*i
        tag, kind, count, value = struct.unpack('<HHII', b[at:at+12])
        if kind in (3, 4):
            size = count * (2 if kind == 3 else 4)
            where = at + 8 if size <= 4 else value
            tags[tag] = struct.unpack(f'<{count}{"H" if kind == 3 else "I"}', b[where:where+size])
    w, h, tw, th = (tags[t][0] for t in (256, 257, 322, 323))
    rows = [array('f', bytes(4*w)) for _ in range(h)]
    across = -(-w // tw)
    for k, off in enumerate(tags[324]):
        top, left = k // across * th, k % across * tw
        part = array('f'); part.frombytes(b[off:off+tw*th*4])
        for r in range(min(th, h - top)):
            n = min(tw, w - left)
            rows[top+r][left:left+n] = part[r*tw:r*tw+n]
    return rows[::-1]


def whole(kind):
    part = {q: tile(f'{sys.argv[1]}/{kind}_{q}.tif') for q in ('sw', 'se', 'nw', 'ne')}
    return [a + b for a, b in zip(part['sw'], part['se'])] + [a + b for a, b in zip(part['nw'], part['ne'])]


def blur_rows(g, r):
    out = []
    for row in g:
        s = list(accumulate([row[0]]*(r+1) + list(row) + [row[-1]]*r))
        out.append([(b - a) / (2*r+1) for a, b in zip(s, s[2*r+1:])])
    return out


def blur(g, r):
    """Three box passes each way, close to a Gaussian."""
    for _ in range(2):
        for _ in range(3): g = blur_rows(g, r)
        g = list(zip(*g))
    return g


def smooth(v):
    v = min(max(v, 0.0), 1.0)
    return v*v*(3 - 2*v)


def points(text, name):
    body = re.search(rf'pub const {name}: [^=]*= \[(.*?)\n\]', text, re.S).group(1)
    return [tuple(map(float, p)) for p in re.findall(r'\(([\d.-]+), ([\d.-]+)\)', body)]


def groomed_lines(text):
    pts = points(text, 'RUN_POINTS')
    body = re.search(r'pub const RUNS: [^=]*= \[(.*?)\n\]', text, re.S).group(1)
    for first, count in re.findall(r'first: (\d+), count: (\d+)', body):
        run = pts[int(first):int(first)+int(count)]
        yield from zip(run, run[1:])
    # The terrain park lane, as in park.blood.
    (bx, by), (ax, ay) = points(text, 'LIFT_POINTS')[6:8]
    l = math.dist((ax, ay), (bx, by)); e, n = (bx-ax)/l, (by-ay)/l
    x, y = ax - 45*n, ay + 45*e
    yield (x, y), (x + 425*e, y + 425*n)


def groom(text):
    """How far each sample is flattened by the groomer, 1 on the piste and 0 from 50 metres away."""
    level = [array('f', bytes(4*SIDE)) for _ in range(SIDE)]
    for (ax, ay), (bx, by) in groomed_lines(text):
        dx, dy = bx-ax, by-ay; run = max(dx*dx + dy*dy, 1e-4)
        for j in range(max(int((min(ay, by)-50)/CELL), 0), min(int((max(ay, by)+50)/CELL)+1, SIDE)):
            y = (j+.5)*CELL
            for i in range(max(int((min(ax, bx)-50)/CELL), 0), min(int((max(ax, bx)+50)/CELL)+1, SIDE)):
                x = (i+.5)*CELL
                t = min(max(((x-ax)*dx + (y-ay)*dy)/run, 0.0), 1.0)
                k = smooth((50 - math.hypot(x-ax-dx*t, y-ay-dy*t))/28)
                if k > level[j][i]: level[j][i] = k
    return level


def snow(ground, level):
    """Wind and snowfall even out gentle ground; faces too steep to hold snow keep their shape."""
    filled, piste = blur(ground, 1), blur(ground, 5)
    out = []
    for j in range(SIDE):
        a, b, f, row = filled[max(j-1, 0)], filled[min(j+1, SIDE-1)], filled[j], []
        for i in range(SIDE):
            slope = math.hypot(f[min(i+1, SIDE-1)] - f[max(i-1, 0)], b[i] - a[i])/(2*CELL)
            bare = smooth((math.degrees(math.atan(slope)) - 36)/12)
            z = f[i] + (ground[j][i] - f[i])*bare
            row.append(z + (piste[j][i] - z)*level[j][i])
        out.append(row)
    return out


def encode(rows):
    """Height codes in twentieths of a metre: one digit for the step from a plane through three neighbours, or `_` and three digits."""
    below = [0]*(SIDE+1)
    for row in rows:
        q = [0]; out = []
        for i, z in enumerate(row):
            v = round(z*20)
            step = v - (q[i] + below[i+1] - below[i]) + 31
            out.append(A[step] if 0 <= step < 63 else '_' + A[v >> 12] + A[v >> 6 & 63] + A[v & 63])
            q.append(v)
        below = q
        yield ''.join(out)


def treetops(ground, surface):
    """Two digits per tree cell: the sample holding the treetop, then its height in half metres; `00` is no tree."""
    crown = [array('f', (s-g for s, g in zip(a, b))) for a, b in zip(surface, ground)]
    n = 0
    for cj in range(SIDE//TREE):
        out = []
        for ci in range(SIDE//TREE):
            tall, j, i = max((crown[j][i], j, i) for j in range(cj*TREE, cj*TREE+TREE) for i in range(ci*TREE, ci*TREE+TREE))
            near = max(crown[b][a] for b in range(max(j-1, 0), min(j+2, SIDE)) for a in range(max(i-1, 0), min(i+2, SIDE)))
            if LOWEST_TREE <= tall < 40 and tall >= near:
                n += 1
                out.append(A[(j % TREE)*TREE + i % TREE] + A[min(round(tall*2), 63)])
            else: out.append('00')
        yield ''.join(out)
    print('trees', n)


ground, surface = whole('dtm'), whole('dom')
rows = snow(ground, groom(open(sys.argv[2]).read()))
print('ground', min(map(min, ground)), max(map(max, ground)))
with open(sys.argv[3], 'w') as f:
    f.write('/// Generated relief and forest: laser-scanned heights (c) Kartverket (CC BY 4.0).\nnamespace freeski.relief_data\n\n')
    f.write(f'pub const SIDE: u64 = {SIDE}\npub const CELL: f32 = {CELL}\npub const TREES: u64 = {SIDE//TREE}\npub const TREE_CELL: f32 = {TREE*CELL}\n\n')
    f.write('/// Snow surface, one string per row from south to north; see `encode` in tools/generate_relief.py.\n')
    f.write(f'pub const HEIGHTS: [str; {SIDE}] = [\n' + ''.join(f'    "{r}",\n' for r in encode(rows)) + ']\n\n')
    f.write('/// Measured treetops, one string per row; see `treetops` in tools/generate_relief.py.\n')
    f.write(f'pub const TREETOPS: [str; {SIDE//TREE}] = [\n' + ''.join(f'    "{r}",\n' for r in treetops(ground, surface)) + ']\n')
