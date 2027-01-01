"""Compare local resource definitions. No saved policy is modified or rebound."""
import argparse
from collections import defaultdict
import json
import re
from pathlib import Path

KINDS = ("mutations", "abilities", "passives", "disorders", "sets")
WATCH = {("mutations", "mouth:328"), ("mutations", "mouth:329")}


def targets(cfg):
    result = defaultdict(set)
    policy = cfg.get("policy", cfg)

    def collect(profile, label, global_library=False):
        parts = profile.get("valuable_parts" if global_library else "allowed", {})
        for slot, ids in parts.items():
            for key in ids:
                result["mutations", key if ":" in key else f"{slot}:{key}"].add(label)
        for field, category in (("skills", "abilities"), ("passives", "passives")):
            for key in profile.get(("valuable_" if global_library else "") + field, []):
                result[category, key].add(label)

    collect(policy, "保护库", True)
    for profile in policy.get("profiles", []):
        collect(profile, "育种 · " + profile["id"])
    for profile in cfg.get("expedition", {}).get("combat_profiles", []):
        collect(profile, "出征 · " + profile["id"])
    return result


def flatten(data, path=""):
    # GON permits duplicate keys. Keep each occurrence and the entry order.
    if isinstance(data, dict) and data:
        for key, value in data.items():
            if key == "entries" and isinstance(value, list) and all(
                    isinstance(e, dict) and set(e) == {"key", "value"} for e in value):
                order = [e["key"] for e in value]
                yield path + "/@order", order
                counts = defaultdict(int)
                for entry in value:
                    label = entry["key"]
                    counts[label] += 1
                    yield from flatten(entry["value"], f"{path}/{label}[{counts[label]}]")
            else:
                yield from flatten(value, path + "/" + key)
    else:
        yield path, data


def fields(categories, kind, item):
    data = {k: v for k, v in item.items() if k not in ("source", "id")}
    if kind == "abilities":
        template = item.get("references", {}).get("template")
        if template:
            data["template"] = categories["ability_templates"].get(template, {}).get("definition")
    return dict(flatten(data))


def classify(changes):
    if not changes:
        return "未变"
    if any(not re.fullmatch(r"/(?:tiers/[^/]+/)?(?:name|description)/[^/]+", c["field"])
           for c in changes):
        return "定义变化"
    def visible(value):
        return re.sub("[\u200b\u2060\ufeff]", "", str(value))
    return "仅排版" if all(visible(c["before"]) == visible(c["after"]) for c in changes) else "仅文本"


def compare(old, new, cfg):
    for catalog in (old, new):
        if catalog.get("schema_version") != 1 or not all(
                isinstance(catalog["categories"].get(k), dict) and catalog["categories"][k] and
                len(catalog["categories"][k]) == catalog["counts"][k] for k in (*KINDS, "ability_templates")):
            raise ValueError("Incomplete catalog")
    if cfg.get("catalog_version", old["catalog_version"]) != old["catalog_version"]:
        raise ValueError("Previous settings and catalog do not match")
    wanted = targets(cfg)
    rows = []
    for kind in KINDS:
        a, b = old["categories"][kind], new["categories"][kind]
        keys = a.keys() | b.keys() | {i for k, i in wanted.keys() | WATCH if k == kind}
        for key in sorted(keys):
            left, right = a.get(key), b.get(key)
            changes = []
            if left is None or right is None:
                status = "两版均缺失" if left is right else ("新增" if left is None else "移除")
            elif left == right and kind != "abilities":
                status = "未变"
            else:
                x, y = fields(old["categories"], kind, left), fields(new["categories"], kind, right)
                for path in sorted(x.keys() | y.keys()):
                    if path in x and path in y and type(x[path]) == type(y[path]) and x[path] == y[path]:
                        continue
                    changes.append({"field": path, "before": x.get(path, "〈缺失〉"),
                                    "after": y.get(path, "〈缺失〉")})
                status = classify(changes)
            if status == "未变" and (kind, key) not in wanted and (kind, key) not in WATCH:
                continue
            name = (right or left or {}).get("name", {})
            rows.append(dict(kind=kind, id=key, name=name.get("zh-cn") or name.get("en") or key,
                             status=status, targets=sorted(wanted.get((kind, key), ())), changes=changes))
    rows.sort(key=lambda r: (not r["targets"], r["status"] in ("未变", "仅排版"), r["kind"], r["id"]))
    return dict(previous=old["catalog_version"], current=new["catalog_version"], rows=rows,
                affected=sum(bool(r["targets"]) and r["status"] not in ("未变", "仅排版") for r in rows))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("previous", "current", "settings", "output"):
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()
    report = compare(*(json.loads(p.read_text(encoding="utf-8-sig"))
                       for p in (args.previous, args.current, args.settings)))
    with args.output.open("x", encoding="utf-8") as out:
        json.dump(report, out, ensure_ascii=False, indent=2)
