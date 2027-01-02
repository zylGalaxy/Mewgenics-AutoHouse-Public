"""Runs only against a freshly extracted package and synthetic file trees."""
from pathlib import Path
import tempfile
import sys
from unittest.mock import patch


def run(bundle):
    sys.path.insert(0,str(bundle/"tools"))
    from house import install as app
    manifest=app.verify_package(bundle)
    assert manifest["edition"]=="user"
    assert app.__file__.startswith(str(bundle))
    def refused(call):
        try:
            call()
        except (ValueError,OSError):
            return
        raise AssertionError("Expected rejection")
    with tempfile.TemporaryDirectory(prefix="AutoHouse-isolated-") as folder:
        game=Path(folder).resolve()
        exe=game/"Mewgenics.exe"
        exe.write_bytes(b"offline synthetic executable")
        name="whatever01.sav"
        refused(lambda:app.diff(game,manifest,name))
        example=manifest|dict(executable_sha256=app.digest(exe))
        check=lambda:app.diff(game,example,name)
        files={k:k.encode() for k in app.FILES}
        for k in ("version.dll","chainloader.ini"):
            (game/k).write_bytes(b"other loader")
            refused(check)
            assert (game/k).read_bytes()==b"other loader"
            (game/k).unlink()
        assert check()["previous"] is None
        first=app.put(game,files,"old",name)
        app.pause(game,False)
        assert app.read_receipt(game)["phase"]=="paused"
        app.pause(game,True)
        old=app.read_receipt(game)
        old_data={k:(game/k).read_bytes() for k in app.FILES}
        original_open=Path.open
        hit=[]
        def interrupt(p,mode="r",*args,**kwargs):
            if not hit and mode=="xb" and p.name=="AutoHouse.dll":
                hit.append(True)
                raise OSError("synthetic interruption")
            return original_open(p,mode,*args,**kwargs)
        with patch.object(Path,"open",interrupt):
            refused(lambda:app.put(game,files,"new",name,old))
        assert hit and app.read_receipt(game)==old and all((game/k).read_bytes()==v for k,v in old_data.items())
        new=app.put(game,files,"new",name,old)
        app.publish(game/app.RECEIPT,new|dict(schema=2))
        refused(check)
        refused(lambda:app.remove(game))
        app.publish(game/app.RECEIPT,new)
        mailbox=game/"mod_logs/autohouse/management-request.json"
        mailbox.parent.mkdir(parents=True)
        mailbox.write_text("{}")
        refused(check)
        mailbox.unlink()
        player=game/"player/settings.json"
        app.publish(player,{"profiles":["saved"]})
        foreign=game/"chainloader.ini"
        foreign.write_bytes(b"custom")
        refused(check)
        assert app.remove(game)["preserved"]==["chainloader.ini"]
        assert foreign.read_bytes()==b"custom" and player.is_file()
        foreign.unlink()
        app.remove(game)
        app.put(game,files,"reinstalled",name)
        assert app.read(player)=={"profiles":["saved"]}
        assert not app.remove(game)["preserved"]
        assert exe.read_bytes()==b"offline synthetic executable"
    from House import report, engine_review
    from time import perf_counter
    import json
    exe=bundle/"build/autohouse/Release/AutoHouseReview.exe"
    for size in (2,24,136):
        started=perf_counter()
        cats=[dict(id=str(i+1),native_id64=str(10000+i),alive=True,stray=False,name="fixture",
                   room_id="R",location_kind="room",in_adventure_box=False,user_protected=False,
                   injured=False,retired=False,is_kitten=False,breeding_eligible=True,expedition_eligible=True,
                   active_skill_slots=["Flash2"],passive_slots=[],physical_parts=[],disorder_slots=[],
                   birth_defects=[],base_stats=[7]*7,compatibility={},native_pair_kinship={}) for i in range(size)]
        s=dict(save_id="whatever01.sav",complete=True,day=1,state_version=1,house_scene_ready=True,
               snapshot_kind="live_house",source=dict(session_id="test",executable_sha256=manifest["executable_sha256"]),
               game_build_id=manifest["game_build_id"],cats=cats,rooms=[dict(id="R",resident_count=size,
                  effective_attributes=dict(Comfort=1,Health=0),native_birth_rules=dict(prevent_kittens=False))],
               native_breeding_inputs=dict(complete=True),food=0)
        with tempfile.TemporaryDirectory() as home:
            snapshot=Path(home)/"snapshot.json"
            app.publish(snapshot,s)
            cfg=dict(schema_version=1,samples=128,rules=dict(game_build_id=s["game_build_id"]),
                     planner=dict(rooms=[dict(id="R",safe=True,role="safe",capacity=size-1)]),
                     policy=dict(asset_library_initialized=False,profiles=[]),
                     husbandry=dict(save_id=s["save_id"],donations=dict(enabled=True,selected=["Tink"])))
            def query(op,**rest):
                return report(s,dict(op=op,**rest),cfg,{},lambda c,q:engine_review(exe,snapshot,c,q))
            first=query("today",query=dict(compare=["1","2"],filters=dict(search="fixture")))
            assert not first["unread"] and first["total"]==size and first["planning_runs"]==0
            assert query("browse",steps=[dict(view=dict(source="catalog",query="flash"))])["total"]==1
            morning=query("morning")
            sim=query("simulate_morning")
            sim.pop("assumptions")
            assert sim.pop("projected")["after"]==size
            assert morning==sim and not morning["actions"] and len(morning["donations"]["holds"])==size
            assert query("team",selected=["1"])["selected"]==["1"] and not query("team")["selected"]
            assert not query("today",previous=json.loads(json.dumps(first["state"])))["unread"]
            if size==24:
                for i,cat in enumerate(cats):
                    cat.update(sex="male" if i<2 else "female",breeding_type="ordinary",
                               compatibility={c["id"]:1. for c in cats if c!=cat},
                               native_pair_kinship={c["id"]:.01 for c in cats if c!=cat},
                               active_skill_slots=["Sparks2"] if i<2 else [],
                               passive_slots=[] if i<2 else ["Barbed"])
                app.publish(snapshot,s)
                goal=dict(id="joint",skills=["Sparks"],passives=["Barbed"])
                cfg["policy"]["profiles"]=[goal]
                split=query("targets",profile=goal)
                assert split["scattered"] and not split["complete"]["holders"]
                pair=query("team",selected=["1","2"])
                assert (pair["before"],pair["after"])==(2,0)
                assert query("team",selected=["1"])["after"]==1
                cats[0]["passive_slots"]=["Barbed"]
                app.publish(snapshot,s)
                joined=query("targets",profile=goal)
                assert not joined["scattered"] and joined["complete"]["holders"]==["1"]
        print("Offline walkthrough:",size,"residents",round(perf_counter()-started,2),"seconds")
    print("Player isolation, upgrade, rollback, collision, pending request, downgrade and reinstall checks passed")


if __name__=="__main__":
    run(Path(sys.argv[1]).resolve(strict=True))
