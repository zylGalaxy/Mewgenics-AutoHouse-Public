"""Local state is bound to a verified campaign, never to a filename alone."""
import json
import hashlib
import os
from pathlib import Path
import shutil
import tempfile
from .daily import identity

SCHEMA = 1


def read(path):
    return json.loads(Path(path).read_text(encoding="utf-8-sig"))


def publish(path, value):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False, mode="w", encoding="utf8") as f:
        tmp = Path(f.name)
        json.dump(value, f, ensure_ascii=False, indent=2, allow_nan=False)
        f.flush()
        os.fsync(f.fileno())
    try:
        os.replace(tmp, path)
    finally:
        tmp.unlink(missing_ok=True)


def runtime_ledger(s, record):
    """Normalize a verified RuntimeBook into a read-only reconciliation input."""
    identity(s)
    if (record["schema"]!=1 or not record["identity"] or record["save_id"]!=s["save_id"]
            or s.get("house_record",{}).get("identity",record["identity"])!=record["identity"]):
        raise ValueError("Check runtime binding")
    protected={}
    for name in ("tasks","collection","movement_locks","pending_returns"):
        for item in record[name]:
            key,native=item["id"],item["native_id64"]
            if not native or protected.setdefault(key,native)!=native:
                raise ValueError("Conflicting ledger identities")
    tracking=s.get("runtime_task_tracking",{})
    tasks_ready=(tracking.get("in_scope") and tracking.get("ready") and
                 all(row["id"] in tracking.get("protected_ids",[]) for row in record["tasks"]))
    return record | dict(campaign=record["identity"],protected=protected,task_config=bool(tasks_ready))


def check(s, state, campaign):
    cats = identity(s)
    if state and "identity" in state and "campaign" not in state:
        state=runtime_ledger(s,state)
    if not campaign or not campaign.strip() or s.get("campaign_identity",campaign)!=campaign:
        raise ValueError("Verified campaign identity required")
    if not state:
        raise ValueError("No ledger. Initialize against a verified observation.")
    if state.get("schema") != SCHEMA:
        raise ValueError("Unsupported ledger schema")
    if state["save_id"] != s["save_id"] or state["campaign"] != campaign:
        raise ValueError("Different campaign")
    expected = state["identities"]
    current = {k:v["native_id64"] for k,v in cats.items() if not v.get("stray")}
    reused = sorted(k for k in current.keys() & expected.keys() if current[k] != expected[k])
    shared = sorted(k for k in current if expected.get(k) == current[k])
    protected = state.get("protected", {})
    missing = sorted(k for k in protected if k not in current)
    if any(expected.get(k) != v for k,v in protected.items()):
        raise ValueError("Protection ledger identity mismatch")
    warnings = []
    if not shared and expected:
        warnings.append("no_common_identity")
    if state["day"] > s["day"]:
        warnings.append("rollback")
    if reused:
        warnings.append("reused_id")
    if missing:
        warnings.append("missing_protected")
    if any(k in current for k in state.get("removed",{})):
        warnings.append("removed_reappeared")
    if state.get("pending"):
        warnings.append("pending_operation")
    if state.get("tasks") and not state.get("task_config"):
        warnings.append("task_settings_missing")
    return dict(warnings=warnings, reused=reused, missing=missing, shared=shared,
                disappeared=sorted(expected.keys()-current.keys()), added=sorted(current.keys()-expected.keys()),
                day_before=state["day"], day_now=s["day"], review_required=bool(warnings))


def initial(s, campaign):
    if not campaign or not campaign.strip():
        raise ValueError("Campaign identity required")
    return dict(schema=SCHEMA,campaign=campaign,save_id=s["save_id"],day=s["day"],
                identities={k:c["native_id64"] for k,c in identity(s).items() if not c.get("stray")},
                protected={},planned=False,completed=0,pending=False,tasks=[],manual_rooms=[],pending_returns=[])


def paired_backup(snapshot, state_path, destination, campaign, save_copy=None):
    s,state = read(snapshot),read(state_path)
    diff=check(s,state,campaign)
    dest=Path(destination)
    if save_copy and Path(save_copy).name!=s["save_id"]:
        raise ValueError("Backup filename differs")
    def digest(path):
        with Path(path).open("rb") as stream:
            return hashlib.file_digest(stream,"sha256").hexdigest()
    hashes={}
    dest.mkdir(parents=True,exist_ok=False)
    for src,name in [(snapshot,"snapshot.json"),(state_path,"ledger.json"),(save_copy,s["save_id"])]:
        if src:
            target=dest/name
            shutil.copyfile(src,target)
            hashes[name]=digest(target)
            if hashes[name]!=digest(src):
                raise ValueError("Backup changed")
    if read(dest/"snapshot.json")!=s or read(dest/"ledger.json")!=state:
        raise ValueError("Observation changed during backup")
    publish(dest/"index.json",dict(schema=1,campaign=campaign,save_id=s["save_id"],day=s["day"],
                                   save_copy=bool(save_copy),sha256=hashes,verification=diff))
    return diff


def rebind(s, state, campaign, reviewed):
    if state and "identity" in state and "campaign" not in state:
        state=runtime_ledger(s,state)
    diff=check(s,state,campaign)
    if diff!=reviewed or diff["warnings"] not in ([],["rollback"]):
        raise ValueError("Review identities, tasks and pending actions before rebinding")
    # Return a separate draft. Do not overwrite a newer official ledger.
    draft=initial(s,campaign)
    for key in ("protected","manual_rooms","pending_returns","tasks","task_config","collection","movement_locks","library"):
        if key in state:
            draft[key]=state[key]
    draft["planned"]=True
    draft["completed"]=state["completed"]
    draft["review_required"]=True
    return draft


def donation_followup(before, after, choices, observed):
    old,new=identity(before),identity(after)
    if (before["save_id"]!=after["save_id"] or before["day"]>after["day"] or
            before.get("campaign_identity")!=after.get("campaign_identity")):
        raise ValueError("Different save")
    findings={}
    disappeared={k for k in old if k not in new}
    for cid,npc in choices.items():
        native=old[cid]["native_id64"]
        fact=observed.get(native,{})
        if cid in new and new[cid]["native_id64"]!=native:
            outcome="identity_conflict"
        elif cid in new:
            outcome="recheck_outside" if new[cid].get("location_kind")!="room" else "still_present"
        elif (before["day"]==after["day"] and disappeared=={cid} and
              before.get("source",{}).get("session_id")==after.get("source",{}).get("session_id") and
              isinstance(before.get("npc_observations",{}).get(npc,{}).get("progress"),int) and
              after.get("npc_observations",{}).get(npc,{}).get("progress")==before["npc_observations"][npc]["progress"]+1 and
              before["npc_observations"][npc].get("cats",{}).get(cid)=={"native_id64":native,"eligible":True}):
            outcome="confirmed_manual"
        elif fact.get("recipient")==npc and fact.get("accepted") is True and fact.get("day")==before["day"]:
            outcome="confirmed_manual"
        else:
            outcome="missing_unconfirmed"
        findings[cid]=outcome
    return dict(findings=findings, refresh_required=True, old_batch_valid=False, quota_used=0,
                eligibility_expired=before["day"]!=after["day"], retry=False, game_writes=False)
