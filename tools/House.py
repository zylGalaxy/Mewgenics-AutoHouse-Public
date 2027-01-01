"""Portable read-only AutoHouse reports. No game process or command mailbox access."""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile

from house import daily, storage, targets, reconciliation


def engine_review(exe, snapshot_path, config, choices):
    with tempfile.TemporaryDirectory(prefix="autohouse-report-") as temp:
        daily_path, options = Path(temp)/"daily.json", Path(temp)/"options.json"
        storage.publish(daily_path,config)
        storage.publish(options,choices)
        process = subprocess.run([str(exe),str(snapshot_path),str(daily_path),str(options)],capture_output=True)
        if process.returncode:
            raise ValueError(process.stderr.decode("utf8", "replace"))
        return json.loads(process.stdout)


def report(s, request, config, catalog, engine):
    cats=daily.identity(s)
    op=request.get("op","today")
    if op=="today":
        return daily.roster(s,request.get("previous"),evidence=request.get("evidence"),
                            query=request.get("query"),ack=request.get("ack",[]),npc=request.get("npc"))
    if op=="rollback_review":
        return reconciliation.rollback_review(request["previous"],s)
    if op=="operations":
        return daily.reconcile_operations(request["journals"])
    if op=="trip":
        return daily.reconcile_trip(s,request["trip"],request.get("evidence"))
    if op=="donation_return":
        return storage.donation_followup(request["before"],s,request["send"],request["evidence"])
    if op=="ledger":
        return storage.check(s,request["state"],request["campaign"])
    if op=="rebind":
        return storage.rebind(s,request["state"],request["campaign"],request["reviewed"])
    library=request.get("library",{"schema":1,"save_id":s["save_id"]})
    if library.get("save_id")!=s["save_id"] or library.get("schema")!=1:
        raise ValueError("Review saved library before import")
    if op=="edit":
        return targets.edit_library(library,request["change"])
    if catalog and catalog.get("game_build_id")!=s["game_build_id"]:
        raise ValueError("Catalog build mismatch")
    if config is None:
        config=dict(schema_version=1,samples=128,rules=dict(game_build_id=s["game_build_id"]),
                    policy=dict(asset_library_initialized=False,profiles=[]),
                    planner=dict(rooms=[dict(id=r["id"],role="manual") for r in s["rooms"]]))
    if op=="evolution":
        return engine(config,{"evolution":request.get("evolution",{})})
    if op in ("morning","simulate_morning"):
        # Identical permission and stock calculations. No projected change
        # is used as proof of a completed native operation.
        choices=request.get("choices",{})
        if choices.get("inventory"):
            raise ValueError("Unexpected inventory flag")
        result=engine(config,choices)
        if op=="simulate_morning":
            result["projected"]=reconciliation.morning_projection(s,config,result)
            result["assumptions"]=request.get("assumptions",{})
        return result
    if op=="targets":
        if "profile" in request:
            profile=request["profile"]
        else:
            profile=library["profiles"][request["name"]]["profile"]
        config=config|{"policy":config["policy"]|{"profiles":[profile]}}
    selected=request.get("selected",[]) if op=="team" else []
    inventory=engine(config,dict(inventory=True,away=selected))
    if op=="browse":
        return targets.Browser(s,catalog,inventory,library).interact(request.get("steps",[]))
    if op=="targets":
        return targets.bottlenecks(profile,inventory,list(cats.values()))
    if op=="team":
        return daily.team(s,inventory,selected,request.get("filters",{}),request.get("status"),request.get("tasks",[]))
    raise ValueError("Unknown report")


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("snapshot",type=Path)
    for name in ("daily","catalog","request","output","engine"):
        parser.add_argument("--"+name,type=Path)
    args=parser.parse_args()
    exe=args.engine or Path(__file__).resolve().parents[1]/"build/autohouse/Release/AutoHouseReview.exe"
    load=storage.read
    request=load(args.request) if args.request else {}
    if request.get("op")=="backup":
        info=storage.paired_backup(args.snapshot,request["ledger"],request["destination"],request["campaign"],request.get("save_copy"))
        print(json.dumps(info,ensure_ascii=False));return
    data=report(load(args.snapshot),request,
                load(args.daily) if args.daily else None,load(args.catalog) if args.catalog else {},
                lambda cfg,choices:engine_review(exe,args.snapshot,cfg,choices))
    if args.output:
        with args.output.open("x",encoding="utf8") as f:
            json.dump(data,f,ensure_ascii=False,indent=2,allow_nan=False)
    else:
        print(json.dumps(data,ensure_ascii=False,allow_nan=False))


if __name__=="__main__":
    try:
        main()
    except (OSError,ValueError,KeyError,TypeError) as error:
        sys.exit("Review failed: "+str(error))
