"""No direct game API. Claim/preview/confirm use the runtime's one-use mailbox."""
import json
import secrets
import time
from pathlib import Path

from .storage import read

QA_SAVE = "autohouseqa03.sav"


def scope(s):
    return dict(session_id=s["source"]["session_id"],save_id=s["save_id"],day=s["day"],state_version=s["state_version"])


def request(logs,s,*,target,choices=None,review=None,confirm=None,cancel=False):
    logs=Path(logs)
    status=read(logs/"startup.json")
    heartbeat=logs/"live-house-heartbeat.json"
    beat=read(heartbeat)
    current=read(logs/"live-house.json")
    if (logs.name!="autohouse-qa" or s["save_id"]!=QA_SAVE or scope(current)!=scope(s) or
        status["management_save_id"]!=QA_SAVE or not s.get("management_ready") or
        not status["capabilities"].get("reviewed_population") or not s["house_record"]["ready"] or
        not s["runtime_task_tracking"]["ready"] or s["source"]["session_id"]!=status["session_id"] or
        beat["session_id"]!=status["session_id"] or not beat["house_ready"] or
        beat["state_version"]!=s["state_version"] or not 0<=time.time()-heartbeat.stat().st_mtime<8):
        raise ValueError("Inactive or stale isolated save")
    execute=confirm is not None and not cancel
    population=dict(confirmed_save=QA_SAVE,confirmed_target=target,choices=choices or {},cancel=cancel)
    token=secrets.token_hex(16)
    message=dict(schema_version=1,request_id=token,execute=execute,**scope(s),actions=[],population=population)
    if execute:
        if not review or not review["success"] or not review["preview_only"] or review["game_writes"]:
            raise ValueError("Need a successful no-write preview")
        report=review["population_preview"]
        if not confirm or confirm!=review["actions"] or confirm!=report["actions"] or any(
                report["scope"][k]!=v for k,v in scope(s).items()):
            raise ValueError("Confirm the exact current list")
        population.update(preview_id=review["request_id"],confirmed=True)
        message["actions"]=confirm
    pending=logs/"management-request.json"
    if pending.exists() or (logs/"management-processing.json").exists():
        raise ValueError("Review unfinished operations before continuing")
    temp=logs/(token+".tmp")
    with temp.open("x",encoding="utf8") as stream:
        json.dump(message,stream)
    temp.rename(pending)
    end=time.monotonic()+120
    while time.monotonic()<end:
        time.sleep(.2)
        file=logs/"management-result.json"
        if file.exists():
            result=read(file)
            if result.get("request_id")==token:return result
    raise TimeoutError("Unknown receipt. Inspect the active ledger. Do not resend.")
