"""Build qml/Veyra/companion/leonida.json for the GTA 6 collectibles companion.

usage: python -I scripts/companion/build_leonida.py <all.geojson>     (needs shapely)

Input: mobile/geojson/all.geojson of "Open GTA 6 Map" by fbritoferreira and contributors
(https://github.com/fbritoferreira/gta6), CC BY 4.0. Changes made here: only the kinds that
count towards 100 % are kept, repeated reports of one spot are merged, names are shortened,
missing areas are filled in from the nearest town, and overrides.json replaces a few texts.

The coastline is drawn from the pin positions alone (a buffer around the land pins). It is
approximate on purpose: the game's own map art must not be copied.
"""
import json
import math
import re
import sys
from pathlib import Path

from shapely.geometry import Point
from shapely.ops import unary_union

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / 'qml/Veyra/companion/leonida.json'
X0, Y0 = 170, 212            # origin of the drawn map in source units
W, H = 465, 572

# id, chip, singular, needed for 100 %, source types
CATEGORIES = [
    ('f', 'Flamingos', 'Cocaine flamingo', 100, ['Cocaine Flamingo']),
    ('c', 'Cards', 'Card', 480, ['Collectible card', '* card']),
    ('w', 'WAiNK', 'WAiNK scan', 100, ['WAiNK landmark', 'WAiNK curiosity', 'WAiNK sculpture', 'Waink Noflusher']),
    ('u', 'Underwater', 'Underwater discovery', 33, ['Underwater discovery']),
    ('m', 'Magazines', 'Magazine', 30, ['Magazine', 'Comics']),
    ('s', 'Styles', 'Style', 70, ['Luxury Watch', 'Magazine Tattoo', "Lucia's Magazine Style", "Jason's Magazine Style"]),
    ('e', 'Meditation', 'Meditation', 15, ['Meditation spot']),
    ('j', 'Stunts', 'Stunt', 300, ['Stunt jump', 'Under the bridge', 'Knife flight', 'BASE jump']),
]
KIND = {
    'Collectible card': 'Collectible card', 'WAiNK landmark': 'WAiNK landmark', 'WAiNK curiosity': 'WAiNK curiosity',
    'WAiNK sculpture': 'WAiNK sculpture', 'Waink Noflusher': 'WAiNK tag', 'Comics': 'Comic',
    'Luxury Watch': 'Luxury watch', 'Magazine Tattoo': 'Tattoo magazine', "Lucia's Magazine Style": 'Lucia style',
    "Jason's Magazine Style": 'Jason style', 'Stunt jump': 'Stunt jump', 'Under the bridge': 'Under the bridge',
    'Knife flight': 'Knife flight', 'BASE jump': 'BASE jump',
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
# Not on land: they would add false coast.
SEA = {'Underwater discovery', 'Treasure', 'Doubloon', 'Easter Egg', 'Shipwreck', 'Fishing spot', 'Under the bridge',
       'Meteorite', 'Message in a bottle', 'Random event', 'Meditation spot', 'Helipad', 'Parachuting', 'Knife flight',
       'BASE jump', 'Marina'}
NUMBERED = {'Cocaine Flamingo': 'Flamingo', 'Collectible card': 'Card', 'Luxury Watch': 'Watch'}
GENERIC = re.compile(r'^(cocaine flamingos?|collectible card|luxury watch|novak watch|magazine|meditation spot|'
                     r'styling magazine|tattoo magazine|card)\W*(\(\d+\))?$', re.I)


def category_of(kind):
    for cid, _, _, _, types in CATEGORIES:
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


def coastline(points):
    cells = {(round(p['x'] / 2), round(p['y'] / 2)) for p in points if p['type'] not in SEA}
    shape = unary_union([Point(x * 2, y * 2).buffer(8, 4) for x, y in cells]).buffer(4).buffer(-7).simplify(.7)
    rings = []
    for part in getattr(shape, 'geoms', [shape]):
        if part.area < 60:
            continue
        for ring in [part.exterior] + [r for r in part.interiors if r.length > 45]:
            rings.append([v for x, y in ring.coords[:-1] for v in (round(x - X0, 1), round(y - Y0, 1))])
    return rings


def main():
    points = [f['properties'] for f in json.loads(Path(sys.argv[1]).read_text(encoding='utf-8'))['features']]
    overrides = json.loads((Path(__file__).parent / 'overrides.json').read_text(encoding='utf-8'))
    towns = [(p['name'], p['x'], p['y']) for p in points if p['type'] == 'City / Town']
    items = []
    for cid, _, single, _, _ in CATEGORIES:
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
        'categories': [{'id': c, 'name': n, 'single': s, 'need': need} for c, n, s, need, _ in CATEGORIES],
        'towns': [{'n': n, 'x': round(x - X0, 1), 'y': round(y - Y0, 1)} for n, x, y in towns],
        'land': coastline(points),
        'items': items,
    }
    ids = [i['id'] for i in items]
    assert len(ids) == len(set(ids)), 'duplicate ids'
    assert all(0 <= i['x'] <= W and 0 <= i['y'] <= H for i in items)
    text = json.dumps(data, ensure_ascii=False, separators=(',', ':')).replace('{"id":', '\n{"id":')
    OUT.write_text(text + '\n', encoding='utf-8', newline='\n')
    for c in data['categories']:
        print(c['name'], sum(i['c'] == c['id'] for i in items), 'listed,', c['need'], 'needed')
    print(OUT, len(text.encode()), 'bytes')


if __name__ == '__main__':
    main()
