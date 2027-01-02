"""One-use player reviews. No external action lists are accepted from the browser."""
from copy import deepcopy
import json
import secrets
import time
from .storage import read, publish
from .batches import scope

EFFECTS = {
    "special_sexed": ("PreventIncest", "kinship_aversion", "性教育书 · 降低近亲择偶权重"),
    "special_seahorse": ("AllowGayKittens", "allow_gay_kittens", "海马 · 允许同性生育，不改变偏好"),
    "special_bottlecap": ("RemoveKittenLimit", "remove_kitten_limit", "瓶盖 · 解除留屋限制"),
    "special_suppressoridol": ("BreedSuppression", "breed_suppression", "抑制繁殖 · 提供舒适度"),
    "special_birthcontrol": ("PreventKittens", "prevent_kittens", "节育 · 阻止生育"),
}


def recognized(item):
    rule=EFFECTS.get(item["type_id"])
    if (rule and item.get("special_effects")==[{"id":rule[0],"value":1}]
            and item.get("native_effect_multiplier")==1 and not item.get("locked",True)):
        return rule


def managed(cfg,s):
    return {r["id"]:r for r in cfg["planner"]["rooms"] if r["role"]!="manual"
            and not (s["save_id"]=="steamcampaign03.sav" and r["id"]=="Floor1_Small")}


def vacant(item,room):
    shape=item["placement_rules"]
    raw=shape["collision_cells_raw"]
    if shape["anchor"]!=[12,12] or len(raw)!=576 or not all(0<=v<=4 for v in raw):
        return None
    cells=[(i%24,i//24,v) for i,v in enumerate(raw) if v]
    if not any(z in (1,2) for x,y,z in cells):return None
    grid=room["geometry"]
    w,h=grid["grid_width"],grid["grid_height"]
    terrain=grid["collision_cells_raw"]
    if not 0<w<=512 or not 0<h<=512 or len(terrain)!=w*h:return None
    # Prefer the lowest feasible support, leaving taller contiguous space above it.
    for y in range(h-1-max(v for _,v,_ in cells),-min(v for _,v,_ in cells)-1,-1):
        for x in range(-min(u for u,_,_ in cells),w-max(u for u,_,_ in cells)):
            if all((z==4 or terrain[(y+v)*w+x+u]==(2 if z==3 else 0)) for u,v,z in cells):
                return [x,y]


def special_options(s,cfg):
    choices=[]
    rooms=managed(cfg,s)
    for item in s["furniture"]:
        rule=recognized(item)
        if not rule:continue
        effect,key,title=rule
        source=item["room_id"]
        for room in s["rooms"]:
            rid=room["id"]
            if rid not in rooms or source and source!=rid:continue
            birth=room["native_birth_rules"]
            if birth.get(key)!=int(bool(source)):continue
            if effect=="PreventIncest" and birth.get("kinship_aversion_effect_enum")!=39:continue
            cfgroom=rooms[rid]
            count=sum(1 for f in s["furniture"] if f["room_id"]==rid and f["special_effects"]==item["special_effects"])
            if count!=int(bool(source)):continue
            note=""
            if source:
                xy=item["live_position_xy"]
                note="收回后该房间将失去此效果"
            else:
                if birth["prevent_kittens"] or birth["breed_suppression"]:continue
                if key in ("prevent_kittens","breed_suppression"):
                    if cfgroom["breeding"] or birth["kinship_aversion"] or birth["allow_gay_kittens"] or birth["remove_kitten_limit"]:continue
                elif not cfgroom["breeding"] or not cfgroom["safe"]:continue
                xy=vacant(item,room)
                if xy is None:continue
                if effect=="PreventIncest":
                    here=[c for c in s["cats"] if c["room_id"]==rid and c.get("alive") and c.get("breeding_eligible")]
                    risk=sum(1 for i,a in enumerate(here) for b in here[i+1:]
                             if (a.get("native_pair_kinship",{}).get(b["id"]) or 0)>.03
                             and a.get("compatibility",{}).get(b["id"],0)>0 and b.get("compatibility",{}).get(a["id"],0)>0)
                    note=f"{risk} 对有双向选择权重的近亲可能受影响，不保证阻止近交"
                elif effect=="AllowGayKittens" and cfg["policy"].get("selection",{}).get("simplify_breeding_types",True):
                    note="当前简化偏好仍开启，放置只改变游戏房间效果"
            action=dict(kind="StoreFurniture" if source else "PlaceFurniture",subject_id=item["instance_id"],room_id=rid,xy=xy)
            choices.append(dict(title=title,note=note,action=action))
    return choices


def cleanup(s,cfg):
    rooms=managed(cfg,s)
    tasks=s.get("runtime_task_tracking",{})
    if tasks.get("in_scope") and not tasks.get("ready"):raise ValueError("任务保护尚未就绪")
    protected=set(tasks.get("protected_ids",[]))|set(cfg["policy"].get("protected_ids",[]))
    actions=[dict(kind="CleanPoop",subject_id=i["instance_id"]) for i in s["furniture"]
             if i["room_id"] in rooms and i["type_id"]=="poop" and i.get("locked") is False]
    for c in s["cats"]:
        if (c["room_id"] in rooms and c.get("alive") is False and c.get("stray") is False
            and c.get("in_adventure_box") is False and c.get("location_kind")=="room" and c.get("native_id64")
            and c.get("user_protected") is False and not c.get("disposal_blocked") and c["id"] not in protected):
            actions.append(dict(kind="TrashDeadCat",subject_id=c["id"]))
    return actions


def furniture_steps(s,preview):
    items={i["instance_id"]:i for i in s["furniture"]}
    steps=[]
    for key in preview["store_first"]:
        i=items[key]
        steps.append(dict(kind="StoreFurniture",subject_id=key,room_id=i["room_id"],xy=i["live_position_xy"]))
    for p in preview["place_after_storage"]:
        steps.append(dict(kind="PlaceFurniture",subject_id=p["instance_id"],room_id=p["to"],xy=p["to_xy"]))
    return steps


def check_session(folder,s):
    startup=read(folder/"startup.json")
    beat=folder/"live-house-heartbeat.json"
    ping=read(beat)
    if (folder.name!="autohouse-user" or startup["edition_manifest"]["edition"]!="user"
        or not startup["capabilities"]["manual_management"] or startup["management_save_id"]!=s["save_id"]
        or not s.get("complete") or not s.get("management_ready") or not s["collection"]["ready"]
        or not ping["house_ready"] or not 0<=time.time()-beat.stat().st_mtime<8
        or ping["session_id"]!=s["source"]["session_id"] or startup["session_id"]!=ping["session_id"]
        or ping["state_version"]!=s["state_version"] or scope(read(folder/"live-house.json"))!=scope(s)):
        raise ValueError("请回到安装时选择的存档，等待猫舍稳定后刷新")
    if s.get("expedition_box",{}).get("members") or any(c.get("in_adventure_box") for c in s["cats"]):
        raise ValueError("请先清空出征盒")


class StalePreview(ValueError):
    """A read-only preview was rejected before any native operation."""


def stale_preview(request,ack):
    return (request.get("execute") is False and ack.get("success") is False
            and ack.get("game_writes") is False and ack.get("results")==[]
            and ack.get("request_id")==request["request_id"]
            and ack.get("error")=="House changed since the published observation; refresh preview")


def send(folder,state,request):
    check_session(folder,state)
    dest=folder/"management-request.json"
    if dest.exists() or (folder/"management-processing.json").exists():
        raise ValueError("有未完成的操作，请核对回执")
    token=request["request_id"]
    tmp=folder/(token+".tmp")
    with tmp.open("x",encoding="utf8") as f:json.dump(request,f,ensure_ascii=False)
    tmp.rename(dest)  # Windows fails if another writer published first.
    deadline=time.monotonic()+max(45,len(request["actions"])*.6+20)
    result=folder/"management-result.json"
    while time.monotonic()<deadline:
        time.sleep(.15)
        if not result.exists():continue
        ack=read(result)
        if ack.get("request_id")!=token:continue
        if stale_preview(request,ack):raise StalePreview(ack["error"])
        if not ack.get("success"):raise ValueError(ack.get("error") or "原生核对失败")
        if not request["execute"] and ack.get("game_writes") is not False:raise ValueError("预览状态异常")
        if request["execute"] and not ack.get("game_writes"):raise ValueError("没有确认变更")
        return ack
    raise TimeoutError("未收到回执，请核对现场，勿重发")


def positions(s):
    return {i["instance_id"]:(i["type_id"],i["room_id"],i["live_position_xy"] if i["room_id"] else None)
            for i in s["furniture"]}


def execute(folder,s,actions,context,record):
    if not actions:raise ValueError("没有待执行步骤")
    furniture=actions[0]["kind"] in ("PlaceFurniture","StoreFurniture")
    batches=[[a] for a in actions] if furniture else [actions]
    expected=positions(s)
    log=dict(scope=scope(s),actions=actions,completed=0,status="started")
    publish(record,log)
    for batch in batches:
        req=dict(schema_version=1,**scope(s),actions=batch,execute=False,request_id=secrets.token_hex(16))
        if context:req["planner_context"]=context
        if furniture:req["furniture_context"]={}
        ack=send(folder,s,req)
        if furniture and ack.get("action")!=batch[0]:raise ValueError("家具预览不一致")
        if not furniture and ack.get("actions")!=batch:raise ValueError("预览清单不一致")
        token=req["request_id"]
        req.update(execute=True,player_preview_id=token,request_id=secrets.token_hex(16))
        if furniture:req["furniture_context"]["preview_id"]=token
        log["request"]=req["request_id"]
        publish(record,log)
        ack=send(folder,s,req)
        after=read(folder/"live-house.json")
        if (any(scope(s)[k]!=scope(after)[k] for k in ("day","save_id","session_id"))
                or ack.get("published_state_version")!=after["state_version"]):raise ValueError("执行后状态已变化，已停止")
        if furniture:
            a=batch[0]
            key=a["subject_id"]
            place=a["kind"]=="PlaceFurniture"
            expected[key]=(expected[key][0],a["room_id"] if place else "",a["xy"] if place else None)
            if not ack.get("furniture_verified") or positions(after)!=expected:raise ValueError("家具读回不一致，已停止")
        else:
            cats={c["id"]:c["room_id"] for c in after["cats"]}
            items=positions(after)
            for a in batch:
                k=a["subject_id"]
                if ((a["kind"]=="MoveCat" and cats.get(k)!=a["target_room"]) or
                    (a["kind"]=="TrashDeadCat" and k in cats) or (a["kind"]=="CleanPoop" and k in items)):
                    raise ValueError("执行后名单不符，请核对现场")
        log["completed"]+=len(batch)
        if log["completed"]==len(actions):log["status"]="verified"
        publish(record,log)
        s=after
        if log["status"]!="verified":
            deadline=time.monotonic()+8
            while read(folder/"live-house-heartbeat.json")["state_version"]!=s["state_version"]:
                if time.monotonic()>deadline:raise TimeoutError("等待房间稳定超时，已停止")
                time.sleep(.15)
    return log
