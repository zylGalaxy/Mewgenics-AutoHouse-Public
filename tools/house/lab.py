"""Isolated, event-addressed scenarios. No game/save adapter."""
from hashlib import blake2b
from pathlib import Path
import json
import math
import statistics as st
import subprocess


ROOT = Path(__file__).resolve().parents[2]
SLOTS = "head body tail mouth texture arms legs eyes eyebrows ears".split()


def default_engine():
    for name in ('evolution', 'autohouse'):
        path = ROOT/'build'/name/'Release/AutoHouseLab.exe'
        if path.is_file():
            return path
    raise FileNotFoundError('Build AutoHouseLab or specify --engine')


def tag(*keys):
    data = json.dumps(keys, ensure_ascii=True, separators=(',', ':')).encode()
    return blake2b(data, digest_size=8).hexdigest()


def draw(*keys):
    return ((int(tag(*keys), 16) >> 12) + .5) / (1 << 52)


def choice(values, *keys):
    return values[int(draw(*keys) * len(values))]


def room(role, capacity, comfort=0, stim=0, health=0, evo=0, prevent=False, **options):
    return dict(role=role, capacity=capacity, comfort=comfort, stim=stim,
                health=health, evo=evo, prevent=prevent, **options)


def cat(where, sex, stats, **other):
    return dict(room=where, sex=sex, stats=stats, age=2, retired=False, active=['Starter'],
                passive=[], parts=[0]*10, kin={}, coi=0., injury=0, stay=0) | other


class Engine:
    def __init__(self, exe):
        self.p = subprocess.Popen([str(exe or default_engine())], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  encoding='utf8', bufsize=1)
        rules = json.loads((ROOT / 'config/rules-27561992.json').read_text(encoding='utf-8-sig'))
        self.send(rules)

    def send(self, obj):
        self.p.stdin.write(json.dumps(obj, allow_nan=False, separators=(',', ':')) + '\n')
        self.p.stdin.flush()

    def __enter__(self):
        return self

    def seven_reserve(self,cats,wash=False,dual=False,sustain=False,renewal_target=0,roster=None):
        pool={k:dict(mask=sum(1<<i for i,v in enumerate(c['stats']) if v==7),
                     age=c['age'],sex=c['sex'],fit=not c['injury'] and not c.get('disorder',False),
                     fresh=not c['retired'] and not c.get('locked'),low=c.get('coi',1.)<.125,
                     kin=c['kin']) for k,c in cats.items() if not c.get('sterile')}
        self.send(dict(kind='synthetic_seven_reserve',cats=pool,wash=wash,dual=dual,sustain=sustain,
                       renewal_target=renewal_target,sustain_squad=roster is not None))
        reply=json.loads(self.p.stdout.readline())
        if roster is not None:
            roster.clear()
            roster.update(reply['roster'])
            return set(reply['stock'])
        return set(reply)

    def __exit__(self, *args):
        self.p.stdin.close()
        self.p.stdout.close()
        if self.p.wait() and args[0] is None:
            raise ValueError("Night engine failed")

    def step(self, cats, rooms, seed, day, options, house='House1', attraction=.62, **kwargs):
        self.send(dict(kind='synthetic_night', cats=cats, rooms=rooms, seed=seed, day=day,
                       options=options, house=house, attraction=attraction, **kwargs))
        line = self.p.stdout.readline()
        if not line:
            raise ValueError(f"Night rejected at seed {seed} day {day}")
        result = json.loads(line)
        if result['game_writes'] is not False:
            raise ValueError('Not an offline engine')
        for move in result['moves']:
            c = cats[move['id']]
            if c['room'] != move['from'] or c.get('locked'):
                raise ValueError('Stale or locked move')
            if sum(x['room'] == move['to'] for x in cats.values()) >= rooms[move['to']]['capacity']:
                raise ValueError('No free place')
            c.update(room=move['to'], stay=0)
        return result


def remove(cats, key):
    c = cats.pop(key)
    for member in cats.values():
        member['kin'].pop(key, None)
    return c


def newborns(cats, rows, seed, day):
    """Retained siblings enter sequentially. Relatedness survives later removals."""
    newborn = []
    for row in rows:
        a, b = row['parents']
        key = 'sim/k' + tag(day, row['token'])
        if key in cats or not all(cats[x]['room'] == row['room'] for x in (a, b)):
            raise ValueError('Identity collision or missing birth parent')
        child = cat(row['room'], int(draw(seed, key, 'sex')*2), row['stats'], age=1,
                    coi=row['coi'], parents=[a, b], born=day, parts=row['parts'],
                    active=row['active'], passive=row['passive'],
                    disorder=draw(seed, key, 'disorder') < row['disorder'])
        def kin(p, other):
            return .5*(1+cats[p]['coi']) if p == other else cats[p]['kin'].get(other, 0.)
        for other, c in cats.items():
            value = (kin(a, other)+kin(b, other))/2
            if value:
                c['kin'][key] = child['kin'][other] = value
        cats[key] = child
        newborn.append(key)
    return newborn


def mutate(c, seed, day, cid, points, *, mechanism='filter', full_chance=.35, pools=None):
    """Synthetic simple/effect tokens. A full pool may also yield a simple part."""
    event = seed, day, cid, 'evolution'
    if draw(*event, 'attempt') >= min(1, max(0, points/100)):
        return None
    full = draw(*event, 'pool') < max(0, min(1, (points-10)/40))
    slots = [i for i, v in enumerate(c['parts']) if v == 0]
    if mechanism == 'single':
        slots = list(range(10))
    elif mechanism != 'filter':
        raise ValueError('Unknown slot policy')
    # Stable random ranks couple the same slots across arms.
    slot = min(slots, key=lambda k: draw(*event, 'slot', k)) if slots else None
    if slot is None or c['parts'][slot] != 0:
        return dict(full=full, key=None)
    if pools is not None:
        pool=pools[SLOTS[slot]]
        value=choice(pool['full' if full else 'common'],*event,'type')
        effect=value not in pool['common']
    else:
        effect = full and draw(*event, 'effect') < full_chance
        value = (800 if effect else 400) + int(3*draw(*event, 'type'))
    c['parts'][slot] = value
    return dict(full=full, key=f'{SLOTS[slot]}:{value}', effect=effect)


def metrics(records, reference, keys):
    """Same seed list in every arm, including failures. Intervals describe sampling only."""
    result = {}
    base = records[reference]
    for arm, paths in records.items():
        if [p['seed'] for p in paths] != [p['seed'] for p in base]:
            raise ValueError('Unpaired paths')
        out = {}
        for key in keys:
            values = [p.get(key, 0) for p in paths]
            diffs = [x-b.get(key, 0) for x, b in zip(values, base)]
            out[key] = dict(mean=st.mean(values), delta=st.mean(diffs),
                            paired_se=st.stdev(diffs)/math.sqrt(len(paths)) if len(paths)>1 else None)
        result[arm] = out
    return result


def save(path, data):
    with Path(path).open('x', encoding='utf8') as f:
        json.dump(data, f, ensure_ascii=False, allow_nan=False, indent=2)
