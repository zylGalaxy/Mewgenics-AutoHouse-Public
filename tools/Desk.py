"""Loopback-only AutoHouse desk. A frozen observation is used for each preview."""
import argparse
import base64
import ctypes
from copy import deepcopy
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import secrets
import subprocess
import sys
import tempfile
import threading
import time
import webbrowser

from House import engine_review
from house import player_actions as player
from house.batches import scope
from house import daily, storage, targets, batches, reconciliation

ROOT=Path(__file__).resolve().parents[1]
STATIC=ROOT/"tools/desk"
CREATE_NO_WINDOW=getattr(subprocess,"CREATE_NO_WINDOW",0)


def icon(s, cat):
    look={"build":s["game_build_id"]}
    for key in ("physical_parts","equipment_slots","injuries","is_kitten","sex_presentation_code"):
        if key in cat:
            look[key]=cat[key]
    for key in ("class_id","old_state_raw","birth_day"):
        if key in cat.get("lifecycle",{}):
            look[key]=cat["lifecycle"][key]
    look["injuries"]=[(x.get("native_index"),x.get("count")) for x in look.get("injuries",[])]
    key=hashlib.sha256(json.dumps([2,s["save_id"],cat["id"],cat["native_id64"],look],
                                 sort_keys=True,separators=(",",":")).encode()).hexdigest()
    for kind in ("tree","card"):
        f=ROOT/"local/portrait-cache"/f"{key}-{kind}.png"
        if f.is_file() and f.stat().st_size<128000:
            return "data:image/png;base64,"+base64.b64encode(f.read_bytes()).decode()
    return None


def executable(path,*args):
    p=subprocess.run([path,*args],capture_output=True,creationflags=CREATE_NO_WINDOW,timeout=240)
    if p.returncode:
        raise ValueError(p.stderr.decode(errors="replace")[:500])
    return p.stdout


def signature(s):
    return [s["save_id"],s["day"],s["source"]["session_id"],s["state_version"]]


def label(row):
    name=row.get("name",{})
    return (name.get("zh-cn") or name.get("en") or str(row.get("id",""))).replace("\u200b","") if isinstance(name,dict) else str(name)


class Desk:
    def __init__(self,args):
        self.a=args
        self.lock=threading.Lock()
        self.engine=args.bin/"AutoHouseReview.exe"
        self.manifest=json.loads(executable(self.engine))
        self.edition=self.manifest["edition"]
        self.catalog=storage.read(args.catalog) if args.catalog else {}
        self.tmp=tempfile.TemporaryDirectory(prefix="AutoHouseDesk-")
        self.work=Path(self.tmp.name)
        self.frozen=self.work/"house.json"
        self.s=None
        self.followup=None
        self.sent={}
        self.reviewed=None
        self.auto=[]
        self.auto_status=""
        self.refresh()
        self.start_day=self.s["day"]

    def refresh(self):
        state=storage.read(self.a.snapshot)
        cats=daily.identity(state)
        if not state.get("house_scene_ready") or state.get("snapshot_kind")!="live_house":
            raise ValueError("当前不在完整猫舍场景")
        if self.catalog and self.catalog["game_build_id"]!=state["game_build_id"]:
            raise ValueError("快照与目录版本不同")
        if self.s and (self.s["save_id"]!=state["save_id"] or self.s["day"]>state["day"]):
            raise ValueError("切换存档或回档，请单独核对")
        key=state["save_id"]
        self.folder=self.a.data/self.edition/("live" if self.a.live else "archives")/key
        self.file=self.folder/"desk.json"
        record=storage.read(self.file) if self.file.exists() else {}
        if record and (record["schema"]!=1 or record["save_id"]!=key):
            raise ValueError("设置格式或存档不匹配")
        old=record.get("roster")
        self.comparison=None
        if self.a.previous:
            previous=storage.read(self.a.previous)
            self.comparison=reconciliation.rollback_review(previous,state)
            if not old and previous["day"]<=state["day"]:
                old=daily.roster(previous)["state"]
        if old and old["members"] and not any(k in cats and v["native_id64"]==cats[k]["native_id64"]
                                              for k,v in old["members"].items()):
            raise ValueError("找不到身份连续的住户，请核对同名存档")
        self.followup=None
        if self.sent and self.s:
            self.followup=storage.donation_followup(self.s,state,self.sent,state.get("donation_receipts",{}))
        self.sent={}
        self.roster=daily.roster(state,old)
        settings=storage.read(self.a.daily) if self.a.daily else dict(schema_version=1,samples=64,
            rules=storage.read(ROOT/"config/rules-27561992.json"),
            planner=dict(adaptive_rooms=True,competition_scoring=True,iterations=100,seed=42,search_move_budget=5,
                rooms=[dict(id=r["id"],role="manual",safe=False,breeding=False,capacity=max(1,r["resident_count"]),pair_capacity=0) for r in state["rooms"]]),
            policy=dict(asset_library_initialized=False,profiles=[]))
        if settings.get("husbandry",{}).get("save_id",key)!=key:
            raise ValueError("每日设置属于另一份存档")
        self.cfg=record.get("config",settings)
        self.furniture_locks=record.get("furniture_locks",{})
        self.library=record.get("library",dict(schema=1,save_id=key,groups={},profiles={}))
        self.library["tasks"]=state.get("runtime_task_tracking",{}).get("frontiers",[])
        for profile in self.cfg.get("policy",{}).get("profiles",[]):
            name=profile["id"]
            self.library["profiles"].setdefault(name,dict(profile=profile,direct=targets.members(profile),groups={}))
        self.team_filters=record.get("team_filters",{})
        self.evolution=record.get("evolution")
        self.s,self.cats=state,cats
        storage.publish(self.frozen,state)
        self.invalidate()
        self.save()

    def invalidate(self):
        self.ticket=None
        self.reviewed=None
        self.index=None
        self.inventory=None
        self.rev=secrets.token_hex(12)

    def save(self):
        storage.publish(self.file,dict(schema=1,save_id=self.s["save_id"],config=self.cfg,furniture_locks=self.furniture_locks,
            library=self.library,roster=self.roster["state"],evolution=self.evolution,team_filters=self.team_filters))

    def verify_live(self):
        if not self.a.live:
            raise ValueError("历史归档不接受实时操作")
        mailbox=self.a.snapshot.parent
        heart=mailbox/"live-house-heartbeat.json"
        ping=storage.read(heart)
        if (not ping.get("house_ready") or not 0<=time.time()-heart.stat().st_mtime<8 or
                ping["session_id"]!=self.s["source"]["session_id"] or ping["state_version"]!=self.s["state_version"]
                or signature(storage.read(self.a.snapshot))!=signature(self.s)):
            raise ValueError("实时状态已经变化，请刷新")
        return mailbox

    def collection(self,q):
        box=self.verify_live()
        led=self.s["collection"]
        if not led.get("ready") or q.get("confirm") is not True:
            raise ValueError("请先核对收藏状态")
        op=q["operation"]
        if op not in ("save","remove","retain","resume","end_defense"):
            raise ValueError("不支持的收藏操作")
        c=self.cats[q["id"]]
        if c["native_id64"]!=q["native"]:
            raise ValueError("猫身份变化")
        ticket=secrets.token_hex(12)
        clock=ctypes.windll.kernel32.GetTickCount64
        clock.restype=ctypes.c_uint64
        data=dict(op=op,id=c["id"],native_id64=c["native_id64"],confirmed=True,request_id=ticket,
                  day=self.s["day"],session_id=self.s["source"]["session_id"],save_id=self.s["save_id"],
                  expires=clock()+14000,revision=led["revision"])
        for k in ("note","move_lock","defend","breeding","after"):
            if k in q:data[k]=q[k]
        if op=="end_defense":
            batch=led["holds"][c["id"]]["batch"]
            data.update(batch=batch,affected={k:v["native_id64"] for k,v in led["holds"].items() if v["batch"]==batch})
        if any((box/f"collection-{k}.json").exists() for k in ("request","processing")):
            raise ValueError("上一项尚未处理")
        tmp=box/(ticket+".tmp")
        with tmp.open("x",encoding="utf8") as f:json.dump(data,f)
        tmp.rename(box/"collection-request.json")
        for _ in range(80):
            time.sleep(.2)
            file=box/"collection-result.json"
            if not file.exists():continue
            ack=storage.read(file)
            if ack.get("request_id")!=ticket:continue
            if not ack.get("success"):raise ValueError(ack.get("error","操作被拒绝"))
            if storage.read(self.a.snapshot).get("collection",{}).get("revision")==ack["revision"]:
                self.refresh()
                return self.overview()
        raise ValueError("回执待核实，未重发。请先刷新核对。")

    def config(self,lib=None):
        cfg=deepcopy(self.cfg)
        profiles={p["id"]:p for p in cfg["policy"].get("profiles",[])}
        for k,v in (lib or self.library)["profiles"].items():
            profiles[k]=v["profile"]
        cfg["policy"]["profiles"]=list(profiles.values())
        return cfg

    def review(self,choices=None,cfg=None):
        return engine_review(self.engine,self.frozen,cfg or self.config(),choices or {})

    def overview(self):
        s=self.s
        names={}
        for category in ("abilities","passives","mutations","furniture","disorders"):
            names.update({k:label(v) for k,v in self.catalog.get("categories",{}).get(category,{}).items()})
        members=[]
        for k,c in self.cats.items():
            row=self.roster["state"]["members"][k]
            members.append(row|dict(age=c.get("lifecycle",{}).get("age_days"),kitten=c.get("is_kitten"),
                parent=c.get("parents",{}),icon=icon(s,c),place=c.get("location_kind"),
                events=[x["kind"] for x in self.roster["today"] if x["id"]==k]))
        furniture=[dict(id=i["instance_id"],name=label(i.get("catalog",{})) or i["type_id"],
                        type=i["type_id"],room=i["room_id"],locked=i.get("locked",True),
                        effects_raw=i.get("special_effects",[]),held=self.furniture_locks.get(i["instance_id"])==i["type_id"],
                        effects={k:n for k,n in i.get("attributes",{}).items() if n}) for i in s.get("furniture",[])]
        online=False
        if self.a.live:
            try:self.verify_live();online=True
            except (OSError,ValueError,KeyError):pass
        return dict(management=self.player_ready(),automation=self.auto,auto_status=self.auto_status,
            specials=self.specials(),rev=self.rev,capabilities=self.manifest["features"],comparison=self.comparison,followup=self.followup,record=s.get("house_record",{}),
            qa=bool(online and self.edition=="developer" and s["save_id"]==batches.QA_SAVE and
                    s.get("reviewed_population_enabled") and s.get("management_ready") and self.a.snapshot.parent.name=="autohouse-qa"),
            save=s["save_id"],day=s["day"],version=s["state_version"],online=online,
            build=s["game_build_id"],edition=self.edition,food=s["food"],capacity=s["food_capacity"],coins=s["coins"],
            appeal=s["global_appeal"],cats=members,rooms=[{k:r[k] for k in ("id","resident_count","effective_attributes")} for r in s["rooms"]],
            furniture=furniture,names=names,collection=s.get("collection",{}),today=self.roster["today"],
            absent=[dict(id=k,name=v.get("name") or k,day=v["seen"]) for k in self.roster["absent"]
                    if (v:=self.roster["state"]["members"][k]).get("alive") and v.get("stray") is False],
            unread=self.roster["unread"],food_balance=self.roster.get("food_balance"),tasks=s.get("runtime_task_tracking",{}),config=self.cfg,library=self.library,
            journal=self.history(),team_filters=self.team_filters,box=s.get("expedition_box",{}),has_catalog=bool(self.catalog))

    def history(self):
        folder=self.a.snapshot.parent
        entries={}
        for name in ("cleanup","moves","adoption","disposal"):
            file=folder/f"daily-{name}-{self.s['save_id']}.json"
            if file.exists():
                data=storage.read(file)
                if data.get("save_id")==self.s["save_id"]:entries[name]=data
        manual=folder/f"operations-{self.s['save_id']}.json"
        runs=[]
        if manual.exists():
            data=storage.read(manual)
            if data.get("save_id")==self.s["save_id"]:runs=list(data["runs"])
        pending=folder/"management-processing.json"
        if pending.exists():
            try:claim=storage.read(pending)
            except FileNotFoundError:claim={}
            if claim.get("save_id")==self.s["save_id"] and claim.get("execute") and not any(
                    r.get("request_id")==claim.get("request_id") for r in runs):
                runs.append(dict(day=claim["day"],request=claim,status="claimed"))
        entries["manual"]=dict(runs=runs)
        return daily.reconcile_operations(entries)

    def specials(self):
        return [row for row in player.special_options(self.s,self.cfg)
                if row["action"]["subject_id"] not in self.furniture_locks]

    def player_ready(self):
        if self.edition!="user" or not self.a.live:return False
        try:
            player.check_session(self.verify_live(),self.s)
            return True
        except (OSError,KeyError,ValueError):return False

    def offer(self,actions,context=None):
        self.ticket=None
        if not actions or not self.player_ready():return {}
        token=secrets.token_hex(16)
        self.ticket=(token,scope(self.s),time.monotonic()+180,deepcopy(actions),deepcopy(context))
        return {"ticket":token}

    def commit(self,key):
        review,self.ticket=self.ticket,None
        if (not review or review[0]!=key or review[1]!=scope(self.s) or time.monotonic()>review[2]
                or not self.player_ready()):raise ValueError("预览已失效，请刷新后重新核对")
        record=self.folder/"operations"/(key+".json")
        try:
            return player.execute(self.verify_live(),self.s,review[3],review[4],record)
        except player.StalePreview as exc:
            count=storage.read(record)["completed"] if record.exists() else 0
            raise player.StalePreview(f"猫舍状态已变化，已完成 {count} 步。请刷新后核对。") from exc
        except Exception as exc:
            count=storage.read(record)["completed"] if record.exists() else 0
            raise ValueError(f"已核实 {count} 步，剩余操作停止。请刷新并核对，勿重复提交。{exc}") from exc
        finally:self.invalidate()

    def plan_player(self,separate=False):
        cfg=self.config()
        if not cfg["policy"].get("profiles") and not cfg["policy"].get("selection",{}).get("all7"):
            raise ValueError("请先在育种目标页保存至少一个方案")
        if not player.managed(cfg,self.s):raise ValueError("请在设置中指定托管房间")
        if separate and sum(any(g.get("allowed",{}).values()) and g.get("minimum_breeders",2)>0
                           for g in cfg["policy"]["profiles"])<2:raise ValueError("独立分房需要两套部位目标")
        policy=cfg["policy"]
        tracking=self.s.get("runtime_task_tracking",{})
        policy["protected_ids"]=sorted(set(policy.get("protected_ids",[]))|set(tracking.get("protected_ids",[])))
        with tempfile.TemporaryDirectory(dir=self.work) as tmp:
            out=Path(tmp)/"plan.json"
            args=["--snapshot",self.frozen,"--manual","--output",out]
            for key in ("policy","planner","rules"):
                path=Path(tmp)/(key+".json")
                storage.publish(path,cfg[key])
                args.extend(["--"+key,path])
            if separate:args.append("--separate-mutations")
            executable(self.a.bin/"AutoHousePlan.exe",*args)
            plan=storage.read(out)
        preview=plan["action_preview"]
        if not preview.get("sequence_feasible") or preview.get("blocked_moves"):
            raise ValueError("房间容量、锁定或安全条件不满足，请调整托管范围")
        context=dict(schema_version=1,sequence_feasible=True,blocked_moves=[],policy=policy,settings=cfg["planner"])
        return dict(status=plan["status"],action_preview=preview,mutation_rooms=plan.get("mutation_rooms"),
                    matches=[r for r in plan["annealed"]["matched_pairs"] if r.get("allocated_profile")],
                    **self.offer(preview["actions"],context))

    def refresh_cleanup(self,actions):
        # No execution request was sent. Recompute only on a newer stable snapshot
        # of the same House day and require an identical list of droppings.
        before=signature(self.s)
        deadline=time.monotonic()+8
        while time.monotonic()<deadline:
            time.sleep(.3)
            live=storage.read(self.a.snapshot)
            if signature(live)[:3]!=before[:3]:break
            if live["state_version"]<=before[3]:continue
            if storage.read(self.a.snapshot.parent/"live-house-heartbeat.json")["state_version"]!=live["state_version"]:continue
            self.refresh()
            if signature(self.s)!=signature(live) or not self.player_ready():break
            current=[a for a in player.cleanup(self.s,self.cfg) if a["kind"]=="CleanPoop"]
            if not current or current!=actions:break
            return self.offer(current)["ticket"]
        raise ValueError("清理范围或连接已变化，请手动核对")

    def run_daily(self):
        # Session-only opt-in. One durable claim per save/day before any submission.
        if not self.auto or self.ticket or not self.a.live:return
        live=storage.read(self.a.snapshot)
        if (not live.get("complete") or live.get("save_id")!=self.s["save_id"]
                or live["source"]["session_id"]!=self.s["source"]["session_id"] or live["day"]<=self.start_day):return
        player.check_session(self.a.snapshot.parent,live)
        if getattr(self,"stable",None)!=scope(live):
            self.stable=scope(live)
            return
        path=self.folder/"operations"/f'daily-{live["day"]}.json'
        if path.exists():return
        self.refresh()
        path.parent.mkdir(parents=True,exist_ok=True)
        with path.open("x",encoding="utf8") as f:json.dump({"status":"claimed","day":self.s["day"]},f)
        try:
            for mode in ("clean","plan"):
                if mode not in self.auto:continue
                if mode=="clean":
                    # Automatic maintenance never disposes of a cat, even a corpse.
                    actions=[a for a in player.cleanup(self.s,self.cfg) if a["kind"]=="CleanPoop"]
                    result=self.offer(actions)
                else:
                    result=self.plan_player()
                    actions=result["action_preview"]["actions"]
                    if len(actions)>5:raise ValueError("超过每日五步，请手动核对")
                if actions:
                    try:
                        self.commit(result["ticket"])
                    except player.StalePreview:
                        if mode!="clean":raise
                        self.commit(self.refresh_cleanup(actions))
                    self.refresh()
                    if mode=="clean" and "plan" in self.auto:
                        deadline=time.monotonic()+8
                        while storage.read(self.a.snapshot.parent/"live-house-heartbeat.json")["state_version"]!=self.s["state_version"]:
                            if time.monotonic()>deadline:raise TimeoutError("清理后未稳定，已停止分房")
                            time.sleep(.15)
                        self.verify_live()
            storage.publish(path,dict(status="verified",day=self.s["day"]))
            self.auto_status=f'第 {self.s["day"]} 天自动操作已核对'
        except Exception as exc:
            self.auto=[]
            self.auto_status="自动操作已暂停，请核对现场。"+str(exc)[:160]
            storage.publish(path,dict(status="stopped",message=self.auto_status))
            raise

    def compute(self,q):
        cfg=self.config()
        with tempfile.TemporaryDirectory(dir=self.work) as tmp:
            out=Path(tmp)/"result.json"
            def document(name,value):
                file=Path(tmp)/(name+".json");storage.publish(file,value);return file
            mode=q["op"]
            if mode=="plan":
                if not self.a.catalog:raise ValueError("分房预览需要本机 catalog.json")
                executable(self.a.bin/"AutoHousePlan.exe","--snapshot",self.frozen,"--daily-config",
                           document("config",cfg),"--catalog",self.a.catalog,"--output",out)
            else:
                if mode=="furniture":
                    options=storage.read(ROOT/"tools/desk/furniture.json")
                    options.update(scope=q["scope"],instance_id=q.get("id",""),minimal_moves=True,start_from_current=True,
                                   food_target=self.s["food_capacity"],appeal_target=self.s["global_appeal"])
                    options["locked_ids"]=[f["instance_id"] for f in self.s["furniture"]
                                           if f["instance_id"] in self.furniture_locks]
                    allowed=player.managed(cfg,self.s)
                    if options["scope"]=="full":
                        options.update(max_changes=16,packing_iterations=1600,iterations=600)
                    if options["scope"]=="room":
                        rid=q.get("room")
                        if rid not in player.managed(cfg,self.s):raise ValueError("请选择受管房间")
                        options.update(scope="full",max_changes=12,packing_iterations=960,iterations=360)
                        allowed={rid:allowed[rid]}
                    cfg["planner"]["search_move_budget"]=0
                    if q.get("local_only"):
                        allowed={k:v for k,v in allowed.items() if v.get("safe")}
                    if not allowed:raise ValueError("请先在设置中选择可调整的受管房间")
                    options["furniture_rooms"]=sorted(allowed)
                    if not cfg["policy"]["profiles"]:cfg["policy"].setdefault("selection",{})["all7"]=True
                else:
                    options=dict(trials=3,days=q["days"],seed=42,workers=2,strategy="daily",maturity_days=2,senior_age=20,
                        senior_daily_mortality=q["hazard"],daily_food=q["supply"],daily_moves=4,cooldown_days=1,
                        move_cost=.01,max_route_kinship=.5)
                    if q.get("period"):
                        options.update(expedition_interval=q["period"],expedition_supply=q["refill"])
                executable(self.a.bin/("AutoHouseFurniture.exe" if mode=="furniture" else "AutoHousePopulation.exe"),
                    self.frozen,document("policy",cfg["policy"]),document("planner",cfg["planner"]),
                    document("rules",cfg["rules"]),document("scenario",options),out)
            result=storage.read(out)
            if self.a.live:self.verify_live()
            if mode=="furniture":
                winner=result["selected"]
                answer={k:result.get(k) for k in ("impact","selected","preview","attribute_comparison","donor_bottlenecks")}
                answer["max_changes"]=1 if options["scope"]=="single" else options["max_changes"]
                answer["rooms"]=result["candidates"][winner]["furniture"]["rooms"]
                answer["before"]=result["candidates"]["original"]["furniture"]["rooms"]
                if result["sequence_checks"][result["candidates"][winner]["furniture_strategy"]]["passed"] and not result["preview"]["cat_moves_after_reobserve"]:
                    answer.update(self.offer(player.furniture_steps(self.s,result["preview"])))
                return answer
            if mode=="plan":
                return {k:result.get(k) for k in ("status","reason","final_selection","action_preview","capacity_diagnostics")}
            return dict(branches={k:v[str(options["days"])] for k,v in result["branches"].items()
                                  if k in ("fixed","daily")},assumptions=result["uncalibrated_sensitivity"])

    def handle(self,q):
        op=q["op"]
        if op=="open":return self.overview()
        if op=="refresh":
            self.refresh();return self.overview()
        # Search is side-effect free. A debounced query may arrive after a
        # group save. Always serve the current index, never relax edit checks.
        if op!="browse" and q.get("rev")!=self.rev:raise ValueError("页面已过期，请刷新")
        if op=="execute":
            if q.get("confirmed") is not True:raise ValueError("请核对清单")
            return self.commit(q["ticket"])
        if op=="auto":
            if not self.player_ready():raise ValueError("等待猫舍就绪")
            modes=q["modes"]
            if type(modes)!=list or not set(modes)<={"clean","plan"}:raise ValueError("不支持的操作")
            if modes and not player.managed(self.cfg,self.s):raise ValueError("请先设置托管房间")
            if "plan" in modes and not self.config()["policy"]["profiles"]:raise ValueError("请先保存育种方案")
            self.auto=modes
            self.start_day=self.s["day"]
            self.auto_status="下个游戏日起生效" if modes else "已关闭"
            return self.overview()
        if op=="clean":
            actions=player.cleanup(self.s,self.cfg)
            return dict(actions=actions,**self.offer(actions))
        if op=="lockPiece":
            f=next(i for i in self.s["furniture"] if i["instance_id"]==q["id"])
            if f["locked"] or f["type_id"]=="poop":raise ValueError("不可调整此件")
            if q["id"] in self.furniture_locks:del self.furniture_locks[q["id"]]
            else:self.furniture_locks[q["id"]]=f["type_id"]
            self.invalidate()
            self.save()
            return self.overview()
        if op=="special":
            options=self.specials()
            row=options[int(q["index"])]
            return dict(**row,**self.offer([row["action"]]))
        if op=="plan" and self.edition=="user":return self.plan_player(q.get("separate") is True)
        if op=="collection":return self.collection(q)
        if op=="ack":
            for k in q["ids"]:
                if k in self.roster["unread"]:
                    self.roster["state"]["events"][k]["unread"]=False
                    del self.roster["unread"][k]
            self.save();return self.overview()
        if op=="preferences":
            flags=q["filters"]
            if any(type(value) is not bool for value in flags.values()) or set(flags)!={"require_all7","reject_injured","reject_defects","reject_disorders"}:
                raise ValueError("请核对筛选条件")
            self.team_filters=flags
            self.save()
            return dict(saved=True)
        if op=="settings":
            cfg=deepcopy(self.cfg)
            h=q["husbandry"]|dict(save_id=self.s["save_id"])
            cfg.update(husbandry=h,max_daily_disposals=q["limit"],max_daily_adoptions=q["adoptions"])
            if {r["id"] for r in q["rooms"]}!={r["id"] for r in self.s["rooms"]}:raise ValueError("房间清单不匹配")
            if self.s["save_id"]=="steamcampaign03.sav" and any(
                    r["id"]=="Floor1_Small" and r["role"]!="manual" for r in q["rooms"]):
                raise ValueError("第三槽一楼小房保留手动")
            cfg["planner"]["rooms"]=q["rooms"]
            cfg["policy"].setdefault("selection",{})["simplify_breeding_types"]=not q["special"]
            self.review({"inventory":True},cfg)
            self.cfg=cfg;self.invalidate();self.save()
            return self.overview()
        if op=="edit":
            updated=targets.edit_library(self.library,q["change"])
            self.review({"inventory":True},self.config(updated["library"]))
            self.library=updated["library"];self.invalidate();self.save()
            return self.overview()
        if op=="browse":
            if not self.index:
                self.inventory=self.review(dict(inventory=True))
                self.index=targets.Browser(self.s,self.catalog,self.inventory,self.library)
            self.index.view=dict(source="house", query="", category="", status="", side="", offset=0)
            self.index.selected.clear();self.index.history.clear()
            return self.index.interact([dict(view=q["view"])])
        if op=="goal":
            goal=targets.compile_profile("draft",q["members"])
            cfg=self.config()
            cfg["policy"]["profiles"]=[goal]
            return targets.bottlenecks(goal,self.review({"inventory":True},cfg),list(self.cats.values()))
        if op=="evolution":
            if not self.evolution and self.a.previous:
                self.evolution=engine_review(self.engine,self.a.previous,self.config(),{"evolution":{}})["ledger"]
            result=self.review({"evolution":{"ledger":self.evolution}})
            self.evolution=result.pop("ledger")
            result.pop("morning",None)
            self.save()
            return result
        if op=="team":
            ids=q["selected"]
            defense=q.get("defense") is True
            capacity=4 if defense else self.s.get("expedition_box",{}).get("free",4)
            if len(ids)!=len(set(ids)) or len(ids)>capacity:
                raise ValueError("可用盒位不足或重复选择")
            inv=self.review(dict(inventory=True,away=ids))
            status=None
            file=self.a.status or self.a.snapshot.parent/"expedition-pool-status.json"
            if file.exists():
                candidate=storage.read(file)
                if candidate.get("session_id")==self.s["source"]["session_id"] and str(candidate.get("state_version"))==str(self.s["state_version"]) and candidate.get("preview"):
                    status=candidate
            return daily.team(self.s,inv,ids,q["filters"],None if defense else status,self.library["tasks"],defense=defense)
        if op=="morning":
            self.reviewed=None
            self.sent=q.get("send",{})
            return self.review(dict(exclude=q.get("exclude",[]),send=self.sent,skip_donation=q.get("skip",False),
                cleanup=dict(schema_version=1,save_id=self.s["save_id"],cleanup_dead=True,cleanup_poop=True)))
        if op=="batch":
            box=self.verify_live()
            if self.edition!="developer" or not self.s.get("reviewed_population_enabled"):
                raise ValueError("未部署独立确认能力")
            if not self.a.daily or self.config()!=storage.read(self.a.daily):
                raise ValueError("手册与本次部署的配置不一致，请核对后重新部署")
            options=self.cfg["husbandry"]
            previous,self.reviewed=self.reviewed,None
            if q["mode"]=="cancel":
                return batches.request(box,self.s,target=options["target"],cancel=True)
            if q["save"]!=self.s["save_id"] or q["target"]!=options["target"]:
                raise ValueError("必须确认当前存档和目标")
            if q["mode"]=="review":
                result=batches.request(box,self.s,target=q["target"],choices=q["choices"])
                if result["success"]:
                    self.reviewed=result
            elif q["mode"]=="confirm" and previous and q["preview_id"]==previous["request_id"]:
                result=batches.request(box,self.s,target=q["target"],review=previous,confirm=q["actions"])
            else:
                raise ValueError("请重新预览完整名单")
            if not result["success"]:
                raise ValueError(result.get("error","本批已停止，请核对结果"))
            return result
        if op in ("plan","furniture","forecast"):return self.compute(q)
        raise ValueError("Unknown operation")


class Handler(BaseHTTPRequestHandler):
    def log_message(self,*args):pass

    def send(self,body,kind="application/json",code=200):
        self.send_response(code)
        self.send_header("Content-Type",kind+"; charset=utf-8")
        self.send_header("Content-Length",str(len(body)))
        self.send_header("Cache-Control","no-store")
        self.send_header("X-Content-Type-Options","nosniff")
        self.send_header("Content-Security-Policy","default-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; frame-ancestors 'none'; base-uri 'none'")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        files={"/":("index.html","text/html"),"/desk.css":("desk.css","text/css"),"/desk.js":("desk.js","text/javascript")}
        if self.path not in files or self.headers.get("Host")!=self.server.host:
            return self.send_error(404)
        name,kind=files[self.path]
        self.send((STATIC/name).read_bytes(),kind)

    def do_POST(self):
        if (self.path!="/report" or self.headers.get("Host")!=self.server.host or
            self.headers.get("Origin")!="http://"+self.server.host or
            not secrets.compare_digest(self.headers.get("X-Desk-Key",""),self.server.key)):
            return self.send_error(403)
        desk=self.server.desk
        try:
            size=int(self.headers.get("Content-Length","0"))
            if not 0<size<524288:raise ValueError("请求过大")
            q=json.loads(self.rfile.read(size))
            if not desk.lock.acquire(timeout=2.0):raise ValueError("上一项计算仍在进行，请稍后再试")
            try:result=desk.handle(q)
            finally:desk.lock.release()
            self.send(json.dumps(result,ensure_ascii=False,allow_nan=False).encode())
        except Exception as e:
            self.send(json.dumps(dict(error=str(e)[:500])).encode(),code=400)


if __name__=="__main__":
    parser=argparse.ArgumentParser()
    parser.add_argument("snapshot",type=Path)
    for name in ("daily","catalog","previous","status","address"):
        parser.add_argument("--"+name,type=Path)
    parser.add_argument("--data",type=Path,default=ROOT/"local/desk")
    parser.add_argument("--bin",type=Path,default=ROOT/"build/autohouse/Release")
    parser.add_argument("--live",action="store_true")
    parser.add_argument("--no-browser",action="store_true")
    args=parser.parse_args()
    if args.live and (args.snapshot.name!="live-house.json" or args.snapshot.parent.name not in ("autohouse","autohouse-user","autohouse-qa")):
        parser.error("Live mode requires the Runtime live-house.json")
    server=ThreadingHTTPServer(("127.0.0.1",0),Handler)
    server.host="127.0.0.1:"+str(server.server_port)
    server.key=secrets.token_urlsafe(28)
    server.desk=Desk(args)
    url="http://"+server.host+"/#"+server.key
    if args.address:args.address.write_text(url,encoding="utf8")
    if not args.no_browser:webbrowser.open(url)
    print("AutoHouse · 仅本机 · Ctrl+C 关闭",flush=True)
    if args.live and server.desk.edition=="user":
        def watch():
            desk=server.desk
            while True:
                time.sleep(3)
                if not desk.lock.acquire(blocking=False):continue
                try:
                    if desk.ticket and time.monotonic()>desk.ticket[2]:desk.ticket=None
                    desk.run_daily()
                except (OSError,ValueError,KeyError,TimeoutError) as exc:
                    print(str(exc),flush=True)
                finally:desk.lock.release()
        threading.Thread(target=watch,daemon=True).start()
    try:server.serve_forever()
    except KeyboardInterrupt:pass
    finally:server.server_close();server.desk.tmp.cleanup()
