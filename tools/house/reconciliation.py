"""Independent read-only action and state checks. Unknown evidence never implies success."""
from collections import Counter
import hashlib
from pathlib import Path
from .daily import identity


def require(test, reason):
    if not test:
        raise ValueError(reason)


def signature(s):
    return (s["game_build_id"],s["save_id"],s["day"],s["source"]["session_id"],s["state_version"])


def cat_map(s, disk=False):
    result={}
    seen=set()
    for c in s["cats"]:
        key=c["id"]
        native=c["native_id64"]
        alive=not c["dead_flag"] if disk else c["alive"]
        require(key and native and native not in seen and key not in result and type(alive) is bool, "Verify roster")
        result[key]=(native,c.get("room_id") or "",alive)
        seen.add(native)
    return result


def items(s,disk=False):
    result={}
    for f in s.get("furniture",[]):
        key=f["instance_id"]
        require(key not in result,"Duplicate furniture")
        room=f["room_id"] or ""
        xy=tuple(f["saved_position" if disk else "live_position_xy"][:2]) if room else ()
        result[key]=(f["type_id"],room,xy)
    return result


def replay(s, actions, manual=(), held=()):
    """Apply a proposed sequence to a copy without reusing the producing selector."""
    cats=cat_map(s)
    objects=items(s)
    raw=identity(s)
    protected=set(held)|set(s.get("runtime_task_tracking",{}).get("protected_ids",[]))
    members={k for k,c in raw.items() if c["alive"] and not c["stray"]}
    known={c["native_id64"]:k for k,c in raw.items()}
    returns={}
    for pending in s.get("pending_returns",[]):
        k,native,room=pending["id"],pending["native_id64"],pending["room_id"]
        require(k and native and room and known.setdefault(native,k)==k
                and returns.setdefault(k,(native,room))==(native,room)
                and (k not in raw or (k in members and raw[k]["native_id64"]==native)), "Conflicting return")
        members.add(k)
        protected.add(k)
    count=len(members)
    changes=[]
    for action in actions:
        op=action["kind"]
        key=action["subject_id"]
        if op in ("CleanPoop","StoreFurniture","PlaceFurniture"):
            item,room,xy=objects[key]
            require(room not in manual,"Manual furniture")
            if op=="CleanPoop":
                require(item=="poop" and room,"Invalid pickup")
                del objects[key]
            elif op=="StoreFurniture":
                require(room and item!="poop" and room==action["room_id"] and xy==tuple(action["xy"]),"Wrong storage source")
                objects[key]=(item,"",())
            else:
                require(not room and action["room_id"] not in manual,"No free inventory item")
                objects[key]=(item,action["room_id"],tuple(action["xy"]))
        else:
            native,room,alive=cats[key]
            c=raw[key]
            require(native==action.get("native_id64",native) and room==action.get("source_room",room),"Changed identity")
            require(room not in manual and not c.get("user_protected",True) and not c.get("locked",False),"Movement restriction")
            if op in ("TrashDeadCat","DiscardLiveCat"):
                require(not c.get("stray",True) and key not in protected and not c.get("disposal_blocked",False)
                        and not c.get("retention") and not c.get("evolution_hold"),"Protected identity")
                require(alive==(op=="DiscardLiveCat"),"Liveness conflict")
                if alive:
                    require(all(c.get(k) is False for k in ("injured","is_kitten","retired","in_adventure_box")),
                            "Unknown or unsafe disposition")
                    count-=1
                del cats[key]
            elif op in ("MoveCat","AcceptStray"):
                dest=action["target_room"]
                require(alive and c["stray"]==(op=="AcceptStray") and dest not in manual
                        and dest in {r["id"] for r in s["rooms"]} and not c.get("in_adventure_box",False),"Unverified move")
                if op=="AcceptStray":
                    require(not room,"Visitor already housed")
                    count+=1
                cats[key]=(native,dest,alive)
            else:
                raise ValueError("Unsupported operation")
        changes.append(dict(action=action,population=count))
    return dict(cats=cats,furniture=objects,population=count,steps=changes,
                occupied=dict(Counter(room for _,room,_ in cats.values() if room and room not in ("HousePipe","AdventureBox"))))


def morning_projection(snapshot,config,report):
    scope={r["id"] for r in config["planner"]["rooms"] if r.get("role")!="manual"}
    manual={r["id"] for r in snapshot["rooms"]}-scope
    plans=(report.get("cleanup_preview") or [])+[
        dict(kind="MoveCat",subject_id=m["id"],source_room=m["from"],target_room=m["to"])
        for m in report.get("moves",[])]
    held=report.get("donations",{}).get("holds",{})
    for action in plans:
        if action["kind"]=="TrashDeadCat":
            require(action["subject_id"] not in held,"Donation hold")
    # A hold forbids removal only. An authorized relocation may still be necessary.
    removed=report.get("actions",[])
    for a in removed:
        require(a["subject_id"] not in held,"Donation hold")
    base=replay(snapshot,[],manual)
    plan=replay(snapshot,plans+removed+report.get("adoptions",[]),manual,config["policy"].get("protected_ids",[]))
    require(report["before"]==base["population"],"Resident census diverged")
    expected=report["after"]+len(report.get("adoptions",[]))
    require(plan["population"]==expected,"Selector and simulation diverged")
    return dict(before=report["before"],after=expected,occupied=plan["occupied"],steps=plan["steps"],
                projected_only=True,game_writes=False)


def verify_receipt(before,result,after,disk,save_copy,reloaded):
    require(before["complete"] and after["complete"] and reloaded["complete"],"Missing full observation")
    require(signature(before)[:4]==signature(after)[:4] and signature(after)[:3]==signature(reloaded)[:3]
            and signature(before)[3]!=signature(reloaded)[3],"Wrong save, day or session")
    path=Path(save_copy)
    with path.open("rb") as stream:
        sha=hashlib.file_digest(stream,"sha256").hexdigest()
    require(path.name==before["save_id"] and disk["day"]==before["day"] and disk["source"]["sha256"].lower()==sha
            and disk["source"]["kind"]=="closed_save_file" and disk["source"]["sqlite_read_only"],"Unbound disk observation")
    require(result.get("game_writes") and result.get("success") and result.get("preview_only") is False and
            result.get("persistence",{}).get("status")=="native_guarded_request_returned","No verified save request")
    actions=result.get("actions") or [result["action"]]
    if not result.get("furniture_verified"):
        require(len(actions)==len(result["results"]) and all(
            step.get("action")==action and step.get("success") and step.get("verified")
            for step,action in zip(result["results"],actions)),"Unverified receipt")
    predicted=replay(before,actions)
    for s,closed in ((after,False),(disk,True),(reloaded,False)):
        require(predicted["cats"]==cat_map(s,closed),"Unexpected resident transition")
        require(predicted["furniture"]==items(s,closed),"Unexpected furniture transition")
        data=s["properties"] if closed else s
        require(data["house_food" if closed else "food"]==before["food"] and
                data["house_gold" if closed else "coins"]==before["coins"],"Resource mismatch")
    return dict(request_id=result["request_id"],save_id=before["save_id"],day=before["day"],
                verified_steps=len(actions),disk_readback_verified=True,reload_verified=True,
                disk_sha256=sha,game_writes=False,retry=False)

def rollback_review(previous, current):
    """Compare observable carriers, never infer a hidden allele or authorize a restore."""
    require(previous["save_id"] == current["save_id"] and
            previous["game_build_id"] == current["game_build_id"], "Different save or build")
    old, new = identity(previous), identity(current)

    def residents(rows):
        return {k:c for k,c in rows.items() if c["alive"] and
                (not c["stray"] or c.get("native_resident_history") is True)}

    def carriers(rows):
        traits = {}
        for k, c in rows.items():
            if c.get("breeding_eligible") is not True:
                continue
            def note(tag):
                traits.setdefault(tag, []).append(k)
            if c.get("base_stats") == [7]*7:
                note("base:all7")
            for field in ("active_skill_slots", "passive_slots"):
                for item in c.get(field, []):
                    name = item.get("id") if isinstance(item, dict) else item
                    if name and name != "None":
                        note(field+":"+name)
            for part in c.get("physical_parts", []):
                if part.get("slot") and part.get("part_id") is not None:
                    note(str(part["slot"])+":"+str(part["part_id"]))
        return traits

    left, right = residents(old), residents(new)
    common = {k for k in left.keys() & right.keys() if left[k]["native_id64"] == right[k]["native_id64"]}
    reused = sorted(k for k in old.keys() & new.keys() if old[k]["native_id64"] != new[k]["native_id64"])
    tracked = set(previous.get("runtime_task_tracking", {}).get("protected_ids", []))
    tracked.update(previous.get("collection", {}).get("members", {}))
    tracked.update(k for k,c in left.items() if c.get("user_protected") or c.get("retention"))
    a, b = carriers(left), carriers(right)
    lost = {tag: sorted(set(a[tag])) for tag in sorted(a.keys()-b.keys())}
    campaign = lambda s: s.get("campaign_identity") or s.get("house_record", {}).get("identity")
    return dict(from_day=previous["day"], to_day=current["day"], shared=len(common),
                absent=sorted(left.keys()-common), added=sorted(right.keys()-common), reused=reused,
                protected_missing=sorted(tracked-common), lost_carriers=lost,
                campaign_matches=bool(common and not reused and campaign(previous)
                                      and campaign(previous)==campaign(current)),
                review_required=True, retry=False, game_writes=False)
