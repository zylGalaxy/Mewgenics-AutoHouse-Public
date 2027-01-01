"""Local target browser. Search and navigation only read the in-memory index."""
from collections import defaultdict
from copy import deepcopy
import json

SLOTS = "head body tail mouth texture arms legs eyes eyebrows ears".split()
SIDES = dict(zip("fur arm leg eye brow ear".split(), SLOTS[4:]))
FIELDS = {"abilities": "active", "passives": "passive", "mutations": "part"}


def text(value):
    return str(value).replace("\u200b", "").casefold().strip()


def local(row, field):
    values = row.get(field) or {}
    return (values.get("zh-cn") or values.get("en") or "").replace("\u200b", "")


def members(profile):
    return sorted({f"part/{part}" for parts in profile.get("allowed", {}).values() for part in parts}
                  | {"active/" + k for k in profile.get("skills", [])}
                  | {"passive/" + k for k in profile.get("passives", [])})


def compile_profile(name, selection, quotas=None):
    if not name.strip() or not selection:
        raise ValueError("Name and select at least one trait")
    p = {"id": name, "skills": [], "passives": [], "allowed": {}}
    for key in sorted(set(selection)):
        kind, item = key.split("/", 1)
        if kind == "part":
            slot, number = item.split(":")
            if slot not in SLOTS or not number.isdecimal():
                raise ValueError("Unknown logical slot or part ID")
            p["allowed"].setdefault(slot, []).append(item)
        elif kind == "active" and item.rstrip("0123456789"):
            base = item.rstrip("0123456789")
            if base not in p["skills"]:
                p["skills"].append(base)
        elif kind == "passive" and item and item != "SkillShare":
            p["passives"].append(item)
        else:
            raise ValueError("Unknown or non-inheritable trait: " + key)
    for k in ("minimum_carriers", "minimum_breeders", "minimum_young", "young_max_age"):
        if k in (quotas or {}):
            if type(quotas[k]) is not int or quotas[k] < 0:
                raise ValueError(k)
            p[k] = quotas[k]
    return p


class Browser:
    def __init__(self, snapshot, catalog, inventory, library):
        self.snapshot, self.library = snapshot, library
        self.rows, self.combos = {}, defaultdict(list)
        self.selected, self.history = set(), []
        self.view = dict(source="house", query="", category="", status="", side="", offset=0)
        self.inventory = inventory
        for category, kind in FIELDS.items():
            for row in catalog.get("categories", {}).get(category, {}).values():
                raw = row["id"]
                if raw in ("None", ""):
                    continue
                key = kind + "/" + (raw.rstrip("0123456789") if kind == "active" else raw)
                entry = self.entry(key)
                if key.endswith("/" + raw) or not entry["catalog"]:
                    entry.update(name=local(row, "name") or raw, catalog=True,
                                 effect=local(row, "description") or json.dumps(
                                     row.get("definition", {}).get("entries", []), ensure_ascii=False))
                entry["aliases"][raw] = [local(row, "name"), local(row, "description")]
        for c in snapshot["cats"]:
            if c.get("alive") is not True or c.get("stray"):
                continue
            cid = c["id"]
            info = inventory["members"][cid]
            keys = set()
            for part in c.get("physical_parts", []):
                side = part["slot"]
                slot = SIDES.get(side.split("_")[0], side)
                key = f"part/{slot}:{part['part_id']}"
                self.entry(key)["sides"].setdefault(side, []).append(cid)
                keys.add(key)
            for kind in ("active", "passive"):
                for native in info["display_" + kind]:
                    value = native.rstrip("0123456789") if kind == "active" else native
                    key = f"{kind}/{value}"
                    self.entry(key)["display"].setdefault(native, []).append(cid)
                    keys.add(key)
            for key in keys:
                row = self.entry(key)
                row["holders"].append(cid)
                if info["available"] and row["inheritable"]:
                    row["donors"].append(cid)
            self.combos[tuple(sorted(keys))].append(cid)
        for group in library.get("groups", {}).values():
            for key in group:
                self.entry(key)
        for p in library.get("profiles", {}).values():
            for key in members(p["profile"]):
                self.entry(key)
        for row in self.rows.values():
            row["reason"] = ("available" if row["donors"] else "not_inherited" if not row["inheritable"]
                             else "unavailable" if row["holders"] else "not_owned")
            row["search"] = text([row[k] for k in ("key", "name", "effect", "aliases", "display")])

    def entry(self, key):
        kind, item = key.split("/", 1)
        return self.rows.setdefault(key, dict(key=key, name=item, category=kind, effect="", catalog=False,
            aliases={}, display={}, sides={}, holders=[], donors=[], inheritable=item not in ("", "SkillShare")))

    def groups(self):
        for traits, holders in sorted(self.combos.items()):
            yield dict(source="house", name=" + ".join(self.rows[k]["name"] for k in traits),
                       members=list(traits), holders=holders)
        for c in self.snapshot["cats"]:
            if c["id"] in self.inventory["members"] and c.get("alive") and not c.get("stray"):
                traits = next((list(t) for t, ids in self.combos.items() if c["id"] in ids), [])
                yield dict(source="cat", name=c.get("name", ""), members=traits, holders=[c["id"]])
        for name, traits in self.library.get("groups", {}).items():
            yield dict(source="groups", name=name, members=traits)
        for name, p in self.library.get("profiles", {}).items():
            yield dict(source="saved", name=name, members=members(p["profile"]))

    def browse(self, **filters):
        view = self.view | filters
        query, source = text(view["query"]), view["source"]
        items, counts, owners, available = [], defaultdict(int), set(), set()
        groups = self.groups() if source not in ("catalog", "global") else []
        if source in ("catalog", "global"):
            groups = (dict(source="catalog", name=r["name"], members=[k]) for k, r in self.rows.items())
        if source == "global":
            from itertools import chain
            groups = chain(groups, self.groups())
        for item in groups:
            if source != "global" and item["source"] != source:
                continue
            rows = [self.entry(k) for k in item["members"]]
            if not rows or query and query not in text([item["name"], item.get("holders"), *[r.get("search", r["key"]) for r in rows]]):
                continue
            passing = [r for r in rows if (not view["category"] or view["category"] in
                       (r["category"], r["key"].split("/")[-1].split(":")[0]))
                       and (not view["side"] or view["side"] in r["sides"])]
            if not passing:
                continue
            # Saved profiles use OR within one slot. An observed combination
            # still refers to the exact cat that supplied both physical sides.
            def matches(field):
                sets = defaultdict(set)
                for row in rows:
                    key = row["key"]
                    condition = key.split(":", 1)[0] if row["category"]=="part" else key
                    sets[condition].update(row[field])
                return set.intersection(*sets.values())
            held = set(item["holders"]) if "holders" in item else matches("holders")
            donors = held & matches("donors")
            if (view["status"] == "owned" and not held or view["status"] == "available" and not donors
                    or view["status"] == "missing" and donors):
                continue
            owners.update(held)
            available.update(donors)
            for category in {r["category"] for r in passing}:
                counts[category] += 1
            items.append(item | dict(holders=sorted(held), donors=sorted(donors)))
        offset = max(0, view["offset"])
        return dict(save_id=self.snapshot["save_id"], day=self.snapshot["day"], view=view, total=len(items),
                    categories=dict(counts), holders=len(owners), donors=len(available), items=items[offset:offset+100],
                    selected=sorted(self.selected), planning_runs=0)

    def interact(self, steps):
        for event in steps:
            if event.get("back") and self.history:
                self.view = self.history.pop()
            if "view" in event:
                self.history.append(self.view)
                self.view = self.view | {"offset": 0} | event["view"]
            if event.get("clear"):
                self.view.update(query="", category="", side="", status="", offset=0)
            for key in event.get("add", []):
                if key not in self.rows or not self.rows[key]["inheritable"]:
                    raise ValueError("Unavailable selection " + key)
                self.selected.add(key)
            self.selected.difference_update(event.get("remove", []))
        result = self.browse()
        result["details"] = {k: {f: v for f, v in self.rows[k].items() if f != "search"}
                             for k in self.selected.union(*(item["members"] for item in result["items"]))}
        return result


def edit_library(library, change):
    """Copy group values into profiles. References alone never define a saved goal."""
    data = deepcopy(library)
    if data.get("schema", 1) != 1:
        raise ValueError("Newer target library")
    groups, plans = data.setdefault("groups", {}), data.setdefault("profiles", {})
    name, op = change["name"], change["op"]
    affected = sorted(k for k, v in plans.items() if name in v.get("groups", {}))
    changed = []
    if op in ("group", "delete"):
        if op == "delete":
            groups.pop(name)
            for k in affected:
                refs = plans[k]["groups"]
                plans[k]["direct"] = sorted(set(plans[k]["direct"] + refs.pop(name)))
        else:
            groups[name] = members(compile_profile(name, change["members"]))
            for k in change.get("sync", []):
                if k not in affected:
                    raise ValueError("Unrelated profile")
                plans[k]["groups"][name] = list(groups[name])
                changed.append(k)
    elif op == "profile":
        plans[name] = dict(direct=sorted(set(change.get("members", []))),
                           groups={g: list(groups[g]) for g in change.get("groups", [])},
                           profile=change.get("quotas", plans.get(name, {}).get("profile", {})))
        changed.append(name)
    else:
        raise ValueError("Unknown library operation")
    for key in changed:
        plan = plans[key]
        traits = set(plan["direct"]).union(*plan["groups"].values())
        plan["profile"] = compile_profile(key, traits, plan["profile"])
        plan.pop("prediction", None)
    tasks = [t for t in data.get("tasks", []) if t["profile_id"] in changed and t.get("stage") not in ("complete", "cancelled")]
    if tasks:
        for key in changed:
            if any(t["profile_id"] == key for t in tasks):
                data.setdefault("pending_migrations", {})[key] = plans[key]
                plans[key] = deepcopy(library["profiles"][key])
    return dict(library=data, affected=affected, protected_tasks=tasks, invalidated=changed, game_writes=False)


def bottlenecks(profile, inventory, cats):
    route = inventory["stock"]["routes"][profile["id"]]
    rooms = inventory["night"]["rooms"]
    by_id = {c["id"]: c for c in cats}
    actions = []
    for key, item in route.items():
        if key == "complete":
            continue
        donors = set(item["breeders"])
        crosses = []
        for a, b in inventory["pairs"]:
            if not donors.intersection((a, b)):
                continue
            kin = by_id[a].get("native_pair_kinship", {}).get(b)
            if kin is None:
                continue
            for rid, r in rooms.items():
                moves = [x for x in (a,b) if by_id[x]["room_id"] != rid]
                if (r["breeding_enabled"] and r["allowed_for_protected"] and not r["risks"]
                        and r["care_places"] >= len(moves)
                        and not any(by_id[x].get("user_protected") or by_id[x].get("locked") for x in moves)):
                    crosses.append(dict(parents=[a,b], kinship=kin, room=rid, moves=moves))
        crosses.sort(key=lambda x:(x["kinship"], len(x["moves"]), x["parents"], x["room"]))
        reasons = []
        if not donors:
            reasons.append("no_source")
        else:
            if len(donors) == 1:
                reasons.append("unique")
            if not item["young"]:
                reasons.append("no_young_replacement")
            if not item["paired"]:
                reasons.append("no_mate")
            elif not crosses:
                reasons.append("no_safe_room_or_unverified_pair")
        step = ("seek_visitor" if not donors else "check_compatibility" if not item["paired"]
                else "review_rooms" if not crosses else "expand_first" if reasons else "combine")
        actions.append(dict(trait=key, reasons=reasons, next=step, pairs=crosses[:8], sources=item))
    slots = defaultdict(set)
    for action in actions:
        key = action["trait"]
        condition = key if key.startswith(("active:", "passive:")) else key.split(":", 1)[0]
        slots[condition].update(action["sources"]["holders"])
    return dict(complete=route["complete"], scattered=not route["complete"]["holders"] and
                bool(slots) and all(slots.values()), targets=actions,
                stages=["candidate", "random_retention", "confirmed_resident_adult"], task_advanced=False)
