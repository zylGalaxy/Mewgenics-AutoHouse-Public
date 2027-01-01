"""Archive-only roster, comparison, trip and operation reconciliation."""
from copy import deepcopy
from collections import Counter
import re


def food_exemption(c, build):
    if build != '27561992':
        return None
    if any((x.get('id') if isinstance(x, dict) else x)=='Vegan' for x in c.get('disorder_slots') or []):
        return 'Vegan'
    parts=[x for x in c.get('physical_parts') or [] if x.get('slot')=='mouth']
    if len(parts)!=1:
        return None
    part=parts[0]
    value=part.get('part_id')
    kind=part.get('native_definition_type')
    if (type(value) is int and part.get('lookup_part_id')==value and part.get('native_index_enabled') is True
            and type(kind) is int and kind>0):
        return {329:'mouth:329', -2:'mouth:-2', 4294967294:'mouth:-2'}.get(value)
    return None


def identity(s):
    if not re.fullmatch(r"[A-Za-z0-9_.-]{1,96}\.sav", s["save_id"]) or not s.get("complete"):
        raise ValueError("Incomplete or unscoped observation")
    cats = {c["id"]: c for c in s["cats"]}
    natives = {c.get("native_id64") for c in cats.values()}
    if len(cats) != len(s["cats"]) or len(natives) != len(cats) or not all(natives):
        raise ValueError("Ambiguous cat identity")
    return cats


def roster(s, previous=None, *, evidence=None, ack=(), query=None, npc=None):
    cats = identity(s)
    evidence = evidence or {}
    previous = previous or {}
    if previous and (previous["save_id"] != s["save_id"] or previous["day"] > s["day"]):
        raise ValueError("Review restored or changed save")
    members = deepcopy(previous.get("members", {}))
    events = deepcopy(previous.get("events", {}))
    for event in ack:
        events[event]["unread"] = False
    rows = []
    for cid, cat in sorted(cats.items()):
        old = members.get(cid)
        native = cat["native_id64"]
        if old and old["native_id64"] != native:
            raise ValueError("Reused cat ID")
        record = {k: cat.get(k) for k in ("id", "native_id64", "name", "room_id", "alive", "stray",
                  "retired", "injured", "expedition_eligible", "breeding_eligible", "in_adventure_box",
                  "base_stats", "effective_stats", "active_skill_slots", "passive_slots", "disorder_slots",
                  "birth_defects", "physical_parts", "disposal_blocked", "collection_guard", "evolution_hold", "user_protected")}
        record["injury_counts"] = deepcopy(cat.get("injury_counts"))
        record["injuries"] = [dict(index=x["native_index"], count=x["count"],
            name=(x.get("metadata") or {}).get("name") or {}) for x in (cat.get("injuries") or [])
            if isinstance(x,dict) and "native_index" in x and "count" in x]
        record["donations"] = (npc or {}).get(cid, {})
        record["holds"] = s.get("collection", {}).get("holds", {}).get(cid, {})
        record["birth_day"] = cat.get("lifecycle", {}).get("birth_day")
        record["seen"] = s["day"]
        fact = evidence.get(native, {})
        record["defense_eligible"] = fact.get("defense_eligible")
        record["retirement_kind"] = fact.get("retirement_kind", "unknown" if cat.get("retired") else "none")
        changes = []
        if previous and old is None:
            # The first morning after a native settlement uses the previous
            # date as the birth day. A newly seen visitor is not a birth.
            life = cat.get("lifecycle", {})
            parents = cat.get("parents") or {}
            overnight = (previous["day"] == s["day"] - 1 and record["birth_day"] == previous["day"]
                         and life.get("age_days") == 1 and cat.get("is_kitten") is True
                         and all(parents.get(k) not in (None, "", "-1", "0") for k in ("parent_a","parent_b")))
            born = record["stray"] is False and (record["birth_day"] == s["day"] or overnight)
            changes.append("born" if born else "discovered")
        if old:
            for key, label in (("injured","injured"), ("retired","retired"), ("alive","revived"),
                               ("expedition_eligible","expedition_eligible"), ("disposal_blocked","protection")):
                if isinstance(old.get(key), bool) and isinstance(record[key], bool) and old[key] != record[key]:
                    changes.append(label if record[key] else {"alive":"confirmed_dead","injured":"healed"}.get(key, label+"_off"))
            before,after=old.get("injury_counts"),record["injury_counts"]
            if (record["alive"] and old.get("injured") and record["injured"] and
                    isinstance(before,list) and isinstance(after,list) and len(before)==len(after)==16 and
                    all(type(n) is int and n>=0 for n in before+after)):
                if any(y>x for x,y in zip(before,after)):
                    changes.append("injury_increased")
                if any(y<x for x,y in zip(before,after)):
                    changes.append("injury_reduced")
            if old.get("room_id") != record["room_id"]:
                changes.append("room_changed")
        if previous and fact.get("trip") == "confirmed_adventure_return" and fact.get("day") == s["day"] and record["room_id"]:
            changes.append("returned")
        for change in changes:
            key = f"{s['day']}/{native}/{change}"
            events.setdefault(key, dict(id=cid, day=s["day"], kind=change, unread=True))
        members[cid] = record
        today = sorted({v["kind"] for v in events.values() if v["day"] == s["day"] and v["id"] == cid})
        rows.append(record | dict(today=today))
    query = query or {}
    compare = [members[k] for k in query.get("compare", []) if k in cats]
    diff = {}
    if len(compare) >= 2:
        for key in ("base_stats","effective_stats","active_skill_slots","passive_slots","physical_parts","injured","birth_defects","disorder_slots"):
            values = [row.get(key) for row in compare]
            if any(v != values[0] for v in values[1:]):
                diff[key] = values
    for key, value in query.get("filters", {}).items():
        if key == "event":
            rows = [r for r in rows if value in r["today"]]
        elif key == "npc":
            rows = [r for r in rows if value in r["donations"]]
        elif key == "search":
            rows = [r for r in rows if value.casefold() in str([r["name"],r["id"]]).casefold()]
        else:
            rows = [r for r in rows if r.get(key) == value]
    cursor = max(0, int(query.get("offset", 0)))
    # A stock delta includes replenishment and other events. Keep it separate
    # from a consumption estimate and never feed a residual into the policy.
    stock=s.get("food")
    count=sum(c.get("alive") is True and c.get("stray") is False for c in cats.values())
    exempt={k:reason for k,c in cats.items() if c.get('alive') is True and c.get('stray') is False
            and c.get('location_kind')=='room' and not c.get('in_adventure_box')
            and (reason:=food_exemption(c,s.get('game_build_id')))}
    before=previous.get("food")
    baseline=previous.get("residents")
    balance=None
    if previous and previous["day"]==s["day"]:
        balance=previous.get("last_balance")
    elif (previous and previous["day"]+1==s["day"] and
          all(type(n) is int and n>=0 for n in (stock,before,baseline)) and
          any(not c.get("stray") and previous["members"].get(k,{}).get("native_id64")==c["native_id64"]
              for k,c in cats.items())):
        balance=dict(day=s["day"],before=before,after=stock,net_decrease=before-stock,
                     one_per_resident=baseline,residual=before-stock-baseline,calibrated=False)
        if previous.get('build')==s.get('game_build_id')=='27561992' and 'food_exemptions' in previous:
            excluded=previous['food_exemptions']
            estimated=max(0,baseline+previous.get('food_adjustment',-len(excluded)))
            balance.update(exemptions=excluded,estimated=estimated,unexplained=before-stock-estimated)
    return dict(state=dict(save_id=s["save_id"], day=s["day"], members=members, events=events,
                           food=stock,residents=count,last_balance=balance,build=s.get('game_build_id'),
                           food_exemptions=exempt,food_adjustment=s.get('verified_daily_food_adjustment',-len(exempt))),food_balance=balance,
                absent=sorted(members.keys()-cats.keys()), unread={k:v for k,v in events.items() if v["unread"]},
                today=[v for v in events.values() if v["day"] == s["day"]], total=len(rows),
                rows=rows[cursor:cursor+150], query=query, compare=compare, differences=diff, planning_runs=0, game_writes=False)


def team(s, inventory, selected, preferences, status=None, tasks=(), *, defense=False):
    cats = identity(s)
    selected = set(selected)
    if not selected <= cats.keys():
        raise ValueError("Unknown trial member")
    status = status or {}
    for k in ("save_id", "day", "state_version"):
        if k in status and str(status[k]) != str(s[k]):
            raise ValueError("Stale expedition observation")
    if status.get("session_id", s["source"]["session_id"]) != s["source"]["session_id"]:
        raise ValueError("Different session")
    preview = status.get("preview", {})
    planned = set(preview.get("planned_parents", []))
    reserved = set(preferences.get("reserved_parents", []))
    pool = {item["id"]: item for item in preview.get("pool", [])}
    rows = {}
    for cid,c in cats.items():
        if c.get("alive") is not True or c.get("stray"):
            continue
        raw = c.get("defense_eligible" if defense else "expedition_eligible")
        if type(raw) is not bool:
            raw = None
        why = preview.get("excluded", {}).get(cid, [])
        reasons = set(why) - {"planned_parent", "not_all7", "injured", "birth_defect", "disorder"}
        donor_risks = sorted(r for r in reasons if r.startswith(("profile_", "unique_profile_", "valuable_part:", "target_skill")))
        if not inventory["members"][cid]["managed"]:
            reasons.add("manual_room")
        for key in ("user_protected","locked","evolution_hold","in_adventure_box","is_kitten","retired"):
            if c.get(key):
                reasons.add(key)
        if defense:
            # Retirement and adventure filters do not establish defense permission.
            reasons.discard("retired")
            if raw is False:
                reasons.add("not_eligible")
            if c.get("location_kind")!="room" or c.get("is_kitten") is not False:
                reasons.add("ineligible_or_unknown")
        elif raw is not True:
            reasons.add("ineligible_or_unknown")
        if cid in reserved:
            reasons.add("player_reserved")
        criteria = {"require_all7": c.get("base_stats") == [7]*7, "reject_injured": c.get("injured") is False,
                    "reject_defects": c.get("birth_defects") == [], "reject_disorders": c.get("disorder_slots") is not None and
                    all((item.get("id") if isinstance(item,dict) else item) in (None,"","None") for item in c["disorder_slots"])}
        filters = [k for k,passed in criteria.items() if preferences.get(k,True) and not passed]
        marked=bool(s.get("collection",{}).get("holds",{}).get(cid,{}).get("batch"))
        rows[cid] = dict(native=raw,marked=marked, restrictions=sorted(reasons), donor_risks=donor_risks, filters=filters,
                         conflict="player" if cid in reserved else "computed_layout" if cid in planned else None,
                         prior_reasons=why, trial_only=why==["planned_parent"] and not reasons and not filters,
                         prior_pool=cid in pool and pool[cid]["native_id64"]==c["native_id64"], execution=False)
    if defense and any(k not in rows or rows[k]["restrictions"] for k in selected):
        raise ValueError("守家试选成员已变化，请重新核对")
    def count(stock):
        return stock["simultaneous_pairs"]
    impacts=[]
    for name,targets in inventory["stock"]["routes"].items():
        for key,before in targets.items():
            after=inventory["after"]["routes"][name][key]
            if before!=after:
                impacts.append(dict(profile=name,target=key,before=before,after=after))
    interrupted=[t["id"] for t in tasks if selected.intersection(t.get("participants", [])+t.get("intermediate_ids",[]))]
    return dict(rows=rows, native_count=sum(r["native"] is True for r in rows.values()),
                prior_pool=sum(r["prior_pool"] for r in rows.values()), planned_only=sum(r["prior_reasons"]==["planned_parent"] for r in rows.values()),
                before=count(inventory["stock"]), after=count(inventory["after"]), impacts=impacts,
                interrupted=interrupted, selected=sorted(selected), game_writes=False, execution=False)


def reconcile_trip(s, trip, facts=None):
    """An observed return to a room does not establish adventure settlement."""
    cats = identity(s)
    facts = facts or {}
    if trip["save_id"] != s["save_id"] or trip["day"] > s["day"]:
        raise ValueError("Trip scope mismatch")
    result = deepcopy(trip)
    pending, restore = [], []
    baseline = set(trip.get("already_boxed", []))
    for cid, item in result["members"].items():
        native = item["native_id64"]
        current, fact = cats.get(cid), facts.get(native,{})
        if current and current["native_id64"] != native:
            raise ValueError("Trip identity changed")
        if fact.get("departed") and item.get("moved") and cid not in baseline:
            item["departed"] = True
        if not current:
            phase = "absent"
        elif current.get("alive") is False:
            phase = "confirmed_dead"
        elif current.get("in_adventure_box"):
            phase = "boxed"
            if cid not in baseline and item.get("moved") and not item.get("departed") and trip.get("cancelled"):
                restore.append(dict(id=cid, room=item["origin"], native_id64=native))
        elif current.get("location_kind") != "room":
            phase = "outside"
        elif not item.get("moved") or cid in baseline:
            phase = "unmanaged"
        else:
            phase = ("job_return" if trip.get("kind")=="butch_job" else "adventure_return") if item.get("departed") else "cancelled_or_unverified"
            item.setdefault("first_room", {k:deepcopy(current.get(k)) for k in ("room_id","injured","injury_counts","retired","breeding_eligible","expedition_eligible","base_stats","active_skill_slots","passive_slots")})
            item["current"] = {k:deepcopy(current.get(k)) for k in item["first_room"]}
        item["phase"]=phase
        if phase in ("boxed","absent","outside") and cid not in baseline and item.get("moved"):
            pending.append(dict(id=cid,native_id64=native,room_id=item["origin"]))
    return dict(trip=result, pending_returns=pending, return_preview=restore,
                pause_conflicts=bool(pending or trip.get("interrupted") or trip.get("assembling")),
                reread_required=bool(restore or trip.get("interrupted")), game_writes=False)


def reconcile_operations(journals):
    steps=[]
    for category, journal in journals.items():
        for run in journal.get("runs", []):
            request, result = run.get("request",{}), run.get("result",{})
            receipts = result.get("results", [])
            for i,action in enumerate(request.get("actions", [])):
                receipt=receipts[i] if i<len(receipts) else {}
                if receipt and receipt.get("action")!=action:
                    raise ValueError("Receipt identity changed")
                state="not_called"
                if receipt.get("called") or result.get("called_index",run.get("called_index"))==i:
                    state="called_pending"
                elif not receipt and i==len(receipts) and run.get("status") in ("claimed","failed") and result.get("game_writes") is not False:
                    state="unknown_after_interrupt"
                if receipt.get("verified") and receipt.get("success"):
                    state="verified"
                    if result.get("persistence",{}).get("status")=="native_guarded_request_returned":
                        state="save_requested"
                if run.get("disk_readback_verified") and run.get("reload_verified") and state in ("verified","save_requested"):
                    state="reload_verified"
                steps.append(dict(category=category,day=run["day"],action=action,state=state))
    return dict(steps=steps, counts=dict(Counter(step["state"] for step in steps)), retry=False, game_writes=False)
