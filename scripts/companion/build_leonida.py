"""Build the data of the GTA 6 collectibles companion.

usage: python -I scripts/companion/build_leonida.py <all.geojson> <data folder>

Input, both of "Open GTA 6 Map" by fbritoferreira and contributors
(https://github.com/fbritoferreira/gta6), CC BY 4.0: mobile/geojson/all.geojson and the
folder public/data (land, surface, roads, rails, routes, labels, places).

Output in qml/Veyra/companion:
- leonida.json: the locations. Changes made here: only the kinds worth collecting are kept,
  repeated reports of one spot are merged, names are shortened, missing areas are filled in
  from the nearest town, and overrides.json replaces a few texts.
- leonida-map.json: the ground of the map, with the outlines thinned out and stored as whole
  numbers. Only line data is used, never the game's map pictures.
"""
import json
import math
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / 'qml/Veyra/companion/leonida.json'
MAP_OUT = ROOT / 'qml/Veyra/companion/leonida-map.json'
X0, Y0 = 170, 212            # origin of the drawn map in source units
W, H = 465, 572
SCALE = 20                   # the ground is stored in twentieths of a map unit

# id, name, singular, needed for 100 %, group, pin colour, source types
# Group 0: the lists of the Collect tab. 1: activities that also count towards 100 %.
# 2: extras that do not. Colours repeat between groups, which have different pin shapes.
CATEGORIES = [
    ('f', 'Flamingos', 'Cocaine flamingo', 100, 0, '#FF6FAE', ['Cocaine Flamingo']),
    ('c', 'Cards', 'Card', 480, 0, '#FFD23F', ['Collectible card', '* card']),
    ('w', 'WAiNK', 'WAiNK scan', 100, 0, '#3DDC84', ['WAiNK landmark', 'WAiNK curiosity', 'WAiNK sculpture', 'Waink Noflusher']),
    ('u', 'Underwater', 'Underwater discovery', 33, 0, '#4C9DFF', ['Underwater discovery']),
    ('m', 'Magazines', 'Magazine', 30, 0, '#FF5A4F', ['Magazine', 'Comics']),
    ('s', 'Styles', 'Style', 70, 0, '#B98CFF', ['Luxury Watch', 'Magazine Tattoo', "Lucia's Magazine Style", "Jason's Magazine Style"]),
    ('e', 'Meditation', 'Meditation', 15, 0, '#35E0DC', ['Meditation spot']),
    ('j', 'Stunts', 'Stunt', 300, 0, '#FF9A3D', ['Stunt jump', 'Under the bridge', 'Knife flight', 'BASE jump']),
    ('g', 'Gang ops', 'Gang operation', 39, 1, '#FF5A4F', ['Gang operation']),
    ('b', "Smash 'n' Grab", "Smash 'n' Grab", 34, 1, '#FFD23F', ["Smash 'n' Grab"]),
    ('p', 'Payday loans', 'Payday loan job', 7, 1, '#3DDC84', ['Payday loan']),
    ('h', 'Hoops', 'Basketball hoop', 90, 1, '#FF9A3D', ['Basketball hoop']),
    ('r', 'Races', 'Race', 30, 1, '#4C9DFF', ['Race']),
    ('d', 'Drone trials', 'Drone time trial', 42, 1, '#35E0DC', ['Drone race']),
    ('t', 'Target decks', 'Target deck', 15, 1, '#B98CFF', ['Target deck']),
    ('o', 'Treasure', 'Treasure', 0, 2, '#FFD23F', ['Treasure', 'Doubloon']),
    ('k', 'Packages', 'Hidden package', 0, 2, '#FF9A3D', ['Hidden package']),
    ('l', 'Loot boxes', 'Yellow loot box', 0, 2, '#D9C58B', ['Yellow Loot Box']),
    ('v', 'Safes', 'Safe', 0, 2, '#3DDC84', ['Safe']),
    ('q', 'Meteorites', 'Meteorite', 0, 2, '#B98CFF', ['Meteorite']),
    ('y', 'Easter eggs', 'Easter egg', 0, 2, '#FF6FAE', ['Easter Egg']),
    ('a', 'Street art', 'Ahol street art', 0, 2, '#35E0DC', ['Ahol Street Art']),
    ('x', 'Weapons', 'Unique weapon', 0, 2, '#FF5A4F', ['Unique Weapon']),
]
GROUP = {c[0]: c[4] for c in CATEGORIES}
KIND = {
    'Collectible card': 'Collectible card', 'WAiNK landmark': 'WAiNK landmark', 'WAiNK curiosity': 'WAiNK curiosity',
    'WAiNK sculpture': 'WAiNK sculpture', 'Waink Noflusher': 'WAiNK tag', 'Comics': 'Comic',
    'Luxury Watch': 'Luxury watch', 'Magazine Tattoo': 'Tattoo magazine', "Lucia's Magazine Style": 'Lucia style',
    "Jason's Magazine Style": 'Jason style', 'Stunt jump': 'Stunt jump', 'Under the bridge': 'Under the bridge',
    'Knife flight': 'Knife flight', 'BASE jump': 'BASE jump',
    'Doubloon': 'Gold doubloon',
}
DEFAULT_HOW = {
    'w': 'Get close on foot, then scan it with the WAiNK app.',
    'u': 'Dive down at the marked spot.',
    'Under the bridge': 'Fly an aircraft under the bridge.',
    'Knife flight': 'Fly a plane on its side through the gap.',
    'BASE jump': 'Jump from the marked spot and open your parachute.',
}
NEEDS = [(r'cutting tool|cut-off tool|need to cut', 'cutting tool'), (r'metal detector', 'metal detector'),
         (r'quad bike', 'quad bike'), (r'\bsanchez\b', 'Maibatsu Sanchez')]
NUMBERED = {'Cocaine Flamingo': 'Flamingo', 'Collectible card': 'Card', 'Luxury Watch': 'Watch'}
BONUS = {       # what every name of the kind says, which the kind above it says already
    'Yellow Loot Box': r'^Yellow Loot Box', 'Safe': r'^(Locked )?Safe\b', 'Meteorite': r'^Meteorite( Fragment)?',
    'Easter Egg': r'^Easter Egg\b', 'Ahol Street Art': r'^Ahol Street Art', 'Doubloon': r'^Gold Doubloons?',
    'Hidden package': r'^Hidden Package\b', 'Drone race': r'^Top Fun Drones',
}
GENERIC = re.compile(r'^(cocaine flamingos?|collectible card|luxury watch|novak watch|magazine|meditation spot|'
                     r'styling magazine|tattoo magazine|card)\W*(\(\d+\))?$', re.I)


def category_of(kind):
    for cid, _, _, _, _, _, types in CATEGORIES:
        if kind in types or ('* card' in types and kind and kind.endswith(' card') and kind != 'Collectible card'):
            return cid
    return None


def sentence(text):
    text = re.sub(r'\s+', ' ', text or '').strip()
    return text[:1].upper() + text[1:] if text else ''


def clean_title(raw, kind, how, number):
    name = re.sub(r'\s+', ' ', raw or '').strip()
    if kind == 'Cocaine Flamingo':
        name = re.sub(r'^Cocaine Flamingos?\b[:\s]*', '', name)
        name = re.sub(r'^\((.*)\)$', r'\1', name)
        if re.fullmatch(r'\d*', name) or re.fullmatch(r'.*#\d+', name):
            name = ''        # a counter says nothing about where it is
    elif kind.endswith(' card'):
        name = re.sub(r'^.*? card:\s*', '', name, flags=re.I)
        name = re.sub(r'\s*\(([^)]+)\)$', lambda m: '' if m[1] == 'Standard' else ', ' + m[1].lower(), name)
    elif kind == 'Luxury Watch':
        name = re.sub(r'^Luxury Watch\b[:\s]*', '', name)
        name = re.sub(r'^\((.*)\)$', r'\1', name)
    elif 'Magazine' in kind:
        name = re.sub(r'^(Styling|Tattoo) Magazine\b[:\s]*', '', name)
        name = re.sub(r'^\((.*)\)$', r'\1', name)
        name = re.sub(r'^Book:\s*', '', name)
    elif kind == 'Meditation spot':
        name = re.sub(r'\s*Meditation( Spot)?$', '', name) or 'Second chance spot'
    elif kind in ('Stunt jump', 'Knife flight', 'BASE jump', 'Under the bridge'):
        name = re.sub(r'^(Under the Bridge:|Stunt Jump)\s*|\s*(Stunt|Base) Jump$|\s*Knife Flight$', '', name, flags=re.I)
    elif kind in BONUS:
        name = re.sub(BONUS[kind], '', name, flags=re.I).strip(' :-')
        name = re.sub(r'^\((.*)\)$', r'\1', name)
    if not name or GENERIC.match(raw or '') and not name:
        first = re.split(r'(?<=[a-z)])[.;:](?:\s|$)|, ', how, maxsplit=1)[0].strip(' .')
        if 3 < len(first) <= 44:
            name = first
        else:
            name = f'{NUMBERED.get(kind, "No.")} {number}'
    return sentence(name)


def nearest_area(x, y, towns):
    name, tx, ty = min(towns, key=lambda t: math.dist((x, y), t[1:]))
    dist = math.dist((x, y), (tx, ty))
    if dist <= 38:
        return 'Near ' + name
    angle = (math.degrees(math.atan2(ty - y, x - tx)) + 360) % 360
    return ['East', 'North-east', 'North', 'North-west', 'West', 'South-west', 'South', 'South-east'][
        int((angle + 22.5) // 45) % 8] + ' of ' + name


def merge(points):
    """One entry for several reports of the same spot; the best described report wins."""
    kept = []
    for p in sorted(points, key=lambda p: -len(p['description'] or '')):
        plain = bool(GENERIC.match(p['name'] or ''))
        if any(math.dist((p['x'], p['y']), (k['x'], k['y'])) < (0.5 if plain else 0.8)
               and (plain or GENERIC.match(k['name'] or '') or k['name'] == p['name']) for k in kept):
            continue
        kept.append(p)
    return kept


def walk(points):
    left = list(points)
    path = [left.pop(min(range(len(left)), key=lambda i: left[i]['x'] + left[i]['y']))]
    while left:
        at = path[-1]
        path.append(left.pop(min(range(len(left)), key=lambda i: math.dist((left[i]['x'], left[i]['y']), (at['x'], at['y'])))))
    return path


def thin(points, tolerance):
    """Ramer-Douglas-Peucker: drop the points that change the line by less than tolerance."""
    keep = {0, len(points) - 1}
    todo = [(0, len(points) - 1)]
    while todo:
        a, b = todo.pop()
        (ax, ay), (bx, by) = points[a], points[b]
        dx, dy = bx - ax, by - ay
        length = math.hypot(dx, dy)
        far, at = tolerance, 0
        for i in range(a + 1, b):
            x, y = points[i][0] - ax, points[i][1] - ay
            d = abs(x * dy - y * dx) / length if length else math.hypot(x, y)
            if d > far:
                far, at = d, i
        if at:
            keep.add(at)
            todo += [(a, at), (at, b)]
    return [points[i] for i in sorted(keep)]


def flat(points):
    """[x0, y0, dx, dy, ...] in 1/SCALE map units."""
    out, px, py = [], 0, 0
    for x, y in points:
        x, y = round((x - X0) * SCALE), round((y - Y0) * SCALE)
        if out and (x, y) == (px, py):
            continue
        out += [x - px, y - py]
        px, py = x, y
    return out


def area(ring):
    return abs(sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(ring, ring[1:] + ring[:1]))) / 2


def rings(polygons, tolerance, smallest):
    """Polygons with holes as loose rings: drawn with the even-odd rule."""
    out = []
    for polygon in polygons:
        for ring in polygon:
            if ring[0] == ring[-1]:
                ring = ring[:-1]
            if len(ring) < 3 or area(ring) < smallest:
                continue
            half = len(ring) // 2       # a closed line has no far end to thin towards
            row = flat(thin(ring[:half + 1], tolerance)[:-1] + thin(ring[half:] + ring[:1], tolerance)[:-1])
            if len(row) >= 6:
                out.append(row)
    return out


def lines(features, tolerance):
    out = []
    for f in features:
        g = f['geometry']
        for line in [g['coordinates']] if g['type'] == 'LineString' else g['coordinates']:
            row = flat(thin(line, tolerance))
            if len(row) >= 4:
                out.append(row)
    return out


def build_map(folder, towns):
    def load(name):
        return json.loads((folder / name).read_text(encoding='utf-8'))
    surface, roads = load('surface.json')['features'], load('roads.json')['features']

    def ground(layer, smallest):
        return rings([f['geometry']['coordinates'] for f in surface if f['properties']['layer'] == layer], .06, smallest)

    def road(kind):
        return lines([f for f in roads if f['properties']['kind'] == kind], .05)
    point = lambda p: {'n': p.get('name') or p['ref'], 'x': round(p['x'] - X0, 1), 'y': round(p['y'] - Y0, 1)}
    seen = [(n, (x, y)) for n, x, y in towns] + [(p['name'], (p['x'], p['y'])) for p in load('labels.json')]
    places = []
    for p in load('places.json'):
        name = re.sub(r'\s*\([NSEW]\)$', '', p['name'])
        # The map names what helps to find the way, once.
        if p['kind'] not in ('building', 'transport', 'civic', 'nature', 'leisure', 'hotel', 'safehouse', 'shop') \
                or re.fullmatch(r'(?i)(construction site|parking lot|park|lifeguard tower|house|building|warehouse|shed|canal|'
                                r'river|lake|bridge|marina|blimp|cell tower.*|tennis court|pier|unknown|apartments?|church|turn \w+|bus stop|train (station|bridge)|'
                                r'tank|lock|silo|crystal|parking garage|welcome sign|car wash|clothes shop|shoe shop|water tower|radio tower|'
                                r'hospital|police station|container crane.*)', name) \
                or any(n == name and math.dist((p['x'], p['y']), at) < 40 for n, at in seen):
            continue
        seen.append((name, (p['x'], p['y'])))
        places.append({**point({**p, 'name': name}), 'k': p['kind']})
    order = ['nature', 'transport', 'civic', 'leisure', 'safehouse', 'hotel', 'building', 'shop']
    places.sort(key=lambda p: order.index(p['k']))
    return {
        'version': 1,
        'credit': 'Open GTA 6 Map (fbritoferreira), CC BY 4.0, https://github.com/fbritoferreira/gta6; outlines thinned out',
        'width': W, 'height': H, 'scale': SCALE,
        'land': rings(load('land.json'), .06, .15),
        'shallow': ground('shallow', 1), 'urban': ground('urban', 1), 'park': ground('park', .5),
        'sand': ground('sand', .3), 'paved': ground('paved', .3), 'building': ground('building', .12),
        'highway': road('highway'), 'main': road('main'), 'street': road('street'), 'minor': road('minor'),
        'rail': lines(load('rails.json')['features'], .06),
        'districts': [point(p) for p in load('labels.json')],
        'towns': [{'n': n, 'x': round(x - X0, 1), 'y': round(y - Y0, 1)} for n, x, y in towns],
        'routes': [point(p) for p in load('routes.json')],
        'places': places,
    }


def main():
    points = [f['properties'] for f in json.loads(Path(sys.argv[1]).read_text(encoding='utf-8'))['features']]
    overrides = json.loads((Path(__file__).parent / 'overrides.json').read_text(encoding='utf-8'))
    towns = [(p['name'], p['x'], p['y']) for p in points if p['type'] == 'City / Town']
    items = []
    for cid, _, single, *_ in CATEGORIES:
        rows = merge([p for p in points if category_of(p['type']) == cid])
        # Area by area, the one with the most entries first. Inside an area each entry is
        # followed by the closest one left, so "next" is never across the map.
        for p in rows:
            p['area'] = p['district'] or nearest_area(p['x'], p['y'], towns)
        size = {}
        for p in rows:
            size[p['area']] = size.get(p['area'], 0) + 1
        rows.sort(key=lambda p: (-size[p['area']], p['area'], p['id']))
        rows = [p for area in dict.fromkeys(p['area'] for p in rows)
                for p in walk([q for q in rows if q['area'] == area])]
        numbers = {}
        used = {}
        for p in rows:
            number = numbers[p['area']] = numbers.get(p['area'], 0) + 1
            how = sentence(p['description'])
            how = re.sub(r'\s*A member reports?(?: that)?\s*(\w)', lambda m: ' ' + m[1].upper(), how).strip()
            how = re.sub(r'\s*\(2 of the 18 meditations\)|\s*Counts as 1 of the 18 meditations\.', '', how)
            how = re.sub(r'^Challenge: ', 'Optional challenge: ', how)
            how = re.sub(r'[;.]*\s*Unlocked: Chapter (\d)', r'. Unlocks in chapter \1.', how).lstrip('. ')
            how = sentence(re.sub(r'\bWaink\b', 'WAiNK', how))
            over = overrides.get(p['id'], {})
            kind = over.get('kind') or KIND.get(p['type']) or (p['type'] if p['type'].endswith(' card') else single)
            title = over.get('title') or clean_title(p['name'], p['type'], how, number)
            how = over.get('how') or how or DEFAULT_HOW.get(p['type']) or DEFAULT_HOW.get(cid) or 'At the marked spot on the map.'
            need = over.get('need') or next((n for rx, n in NEEDS if re.search(rx, how, re.I)), '')
            if not need:
                need = {'w': 'WAiNK app', 'u': 'scuba gear'}.get(cid) or \
                       {'Under the bridge': 'an aircraft', 'Knife flight': 'a plane', 'BASE jump': 'parachute'}.get(p['type'], '')
            key = (p['area'], title.lower())
            used[key] = used.get(key, 0) + 1
            if used[key] > 1:
                title = f'{title} ({used[key]})'
            entry = {'id': p['id'], 'c': cid, 'k': kind, 'a': p['area'], 't': title, 'h': how,
                     'x': round(p['x'] - X0, 1), 'y': round(p['y'] - Y0, 1)}
            if need:
                entry['n'] = need
            if cid == 'e' and p['id'] not in ('meditation-002', 'meditation-011'):
                for who in ('Jason', 'Lucia'):      # each spot counts once per character
                    how_who = re.sub(r'\s*Meditate once as Jason and once as Lucia\.?', '', how).strip()
                    items.append({**entry, 'id': p['id'] + who[0], 't': f'{title}, as {who}', 'h': how_who, 'n': 'play as ' + who})
            else:
                items.append(entry)
    data = {
        'version': 1,
        'credit': 'Map data: Open GTA 6 Map (fbritoferreira), CC BY 4.0',
        'creditUrl': 'https://github.com/fbritoferreira/gta6',
        'width': W, 'height': H,
        'categories': [{'id': c, 'name': n, 'single': s, 'need': need, 'group': group, 'color': color}
                       for c, n, s, need, group, color, _ in CATEGORIES],
        'items': items,
    }
    ids = [i['id'] for i in items]
    assert len(ids) == len(set(ids)), 'duplicate ids'
    assert all(0 <= i['x'] <= W and 0 <= i['y'] <= H for i in items)
    text = json.dumps(data, ensure_ascii=False, separators=(',', ':')).replace('{"id":', '\n{"id":')
    OUT.write_text(text + '\n', encoding='utf-8', newline='\n')
    ground = json.dumps(build_map(Path(sys.argv[2]), towns), ensure_ascii=False, separators=(',', ':'))
    MAP_OUT.write_text(ground + '\n', encoding='utf-8', newline='\n')
    print(MAP_OUT, len(ground.encode()), 'bytes')
    for c in data['categories']:
        print(c['name'], sum(i['c'] == c['id'] for i in items), 'listed,', c['need'], 'needed')
    print(OUT, len(text.encode()), 'bytes')


if __name__ == '__main__':
    main()
