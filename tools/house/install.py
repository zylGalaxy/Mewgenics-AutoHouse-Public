"""Manifest-bound player loader installation. No save edits or process launch."""
from pathlib import Path
import hashlib
import json
import re
import shutil
import subprocess
import sys
import tempfile
import uuid
from .storage import read, publish

FILES = ("version.dll", "chainloader.ini", "mods/autohouse-user/AutoHouse.dll",
         "mods/autohouse-user/catalog.json", "mods/autohouse-user/user/snapshot-policy.json")
RECEIPT = ".autohouse-user-install.json"
INI = "[Chainloader]\nScanPath=mods/autohouse-user\nScanGameDir=0\nMewtatorManifest=\nEnabled={}\nLogging=1\nEnableEPFallback=0\n"


def digest(p):
    with Path(p).open("rb") as f:
        return hashlib.file_digest(f,"sha256").hexdigest()


def child(root,name):
    root=Path(root).resolve(strict=True)
    path=root/name
    if not path.resolve().is_relative_to(root) or path.resolve()!=path:
        raise ValueError("Unexpected path or link")
    return path


def verify_package(root):
    manifest=read(root/"package.json")
    if manifest["schema_version"]!=1 or manifest["edition"]!="user" or manifest["config_schema"]!=1:
        raise ValueError("Not a supported user package")
    files={item["path"]:item["sha256"].lower() for item in manifest["files"]}
    required={"build/autohouse/Release/"+f for f in ("AutoHouse.dll","version.dll","AutoHouseReview.exe")}
    if not required<=files.keys() or len(files)!=len(manifest["files"]):
        raise ValueError("Missing or duplicate package entries")
    for name,sha in files.items():
        if digest(child(root,name))!=sha:
            raise ValueError("Package file changed: "+name)
    return manifest


def read_receipt(game):
    file=child(game,RECEIPT)
    if not file.exists():
        return None
    state=read(file)
    if (state.get("schema")!=1 or state.get("edition")!="user" or state["game"]!=str(game.resolve())
            or set(state["files"])!=set(FILES) or state.get("phase") not in ("installed","installing","paused")):
        raise ValueError("Unknown or newer installation record")
    return state


def diff(game, manifest, save):
    if not re.fullmatch(r"[a-zA-Z0-9_.-]{1,96}\.sav",save):
        raise ValueError("Select a save filename")
    if digest(child(game,"Mewgenics.exe"))!=manifest["executable_sha256"].lower():
        raise ValueError("Unsupported executable")
    state=read_receipt(game)
    if state and state["phase"]=="installing":
        raise ValueError("Recover interrupted installation first")
    for name in FILES:
        dest=child(game,name)
        if state:
            if not dest.is_file() or digest(dest)!=state["files"][name]:
                raise ValueError("Installed file changed: "+name)
        elif dest.exists():
            raise ValueError("Loader or file already exists: "+name)
    module=child(game,"mods/autohouse-user")
    if module.exists() and any(p.is_file() and p.relative_to(game).as_posix() not in FILES for p in module.rglob("*")):
        raise ValueError("Unmanaged module files")
    for folder in ("autohouse","autohouse-user"):
        logs=child(game,"mod_logs/"+folder)
        if logs.exists():
            if any(logs.glob("*-processing.json")) or any(logs.glob("*-request.json")):
                raise ValueError("Resolve outstanding requests first")
            for journal in logs.glob("daily-*.json"):
                runs=read(journal).get("runs",[])
                verified=max((row["day"] for row in runs if row.get("status")=="verified"),default=-1)
                if any(row.get("status")=="claimed" or (row.get("status")=="failed" and
                       (folder!="autohouse" or row.get("day",verified)>=verified)) for row in runs):
                    raise ValueError("Review incomplete operation")
    return dict(previous=state, revision=manifest["revision"], save_id=save, files=list(FILES),
                resets_execution=True, carries_player_data=False)


def remove(game):
    state=read_receipt(game)
    if not state:
        raise ValueError("No installation owned by this edition")
    kept=[]
    for name,sha in state["files"].items():
        dest=child(game,name)
        if not dest.exists():
            continue
        if dest.is_file() and digest(dest)==sha:
            dest.unlink()
        else:
            kept.append(name)
    if not kept:
        child(game,RECEIPT).unlink()
    return dict(preserved=kept,save_rollback=False)


def put(game, payload, revision, save, previous=None):
    if set(payload)!=set(FILES) or read_receipt(game)!=previous:
        raise ValueError("Installation scope changed")
    paths={name:child(game,name) for name in FILES}
    for name,path in paths.items():
        if previous:
            if digest(path)!=previous["files"][name]:
                raise ValueError("Modified installation")
        elif path.exists():
            raise ValueError("Unexpected destination")
    before={name:path.read_bytes() for name,path in paths.items()} if previous else {}
    marker=child(game,RECEIPT)
    state=dict(schema=1,game=str(game.resolve()),edition="user",revision=revision,save_id=save,phase="installing",
               files={name:hashlib.sha256(data).hexdigest() for name,data in payload.items()})
    publish(marker,state)
    copied=[]
    try:
        # Commit the proxy last. Preserve foreign files even during rollback.
        for name in reversed(FILES):
            dest=paths[name]
            dest.parent.mkdir(parents=True,exist_ok=True)
            if previous:
                if digest(dest)!=previous["files"][name]:
                    raise ValueError("Destination changed")
                dest.unlink()
            with dest.open("xb") as f:
                copied.append(name)
                f.write(payload[name])
        state["phase"]="installed"
        publish(marker,state)
        return state
    except BaseException:
        for name in copied:
            path=paths[name]
            if path.is_file() and digest(path)==state["files"][name]:
                path.unlink()
        for name,data in before.items():
            if not paths[name].exists():
                with paths[name].open("xb") as f:
                    f.write(data)
        if previous:
            publish(marker,previous)
        elif not any(path.exists() for path in paths.values()):
            marker.unlink(missing_ok=True)
        raise


def pause(game,enabled):
    state=read_receipt(game)
    if not state or state["phase"]=="installing":
        raise ValueError("No complete user installation")
    for name,sha in state["files"].items():
        if digest(child(game,name))!=sha:
            raise ValueError("Changed installation")
    path=child(game,"chainloader.ini")
    path.write_bytes(INI.format(int(enabled)).encode())
    state["files"]["chainloader.ini"]=digest(path)
    state["phase"]="installed" if enabled else "paused"
    publish(child(game,RECEIPT),state)


def operate(root, game, action, save, data):
    # PowerShell entry checks game status before any operation.
    if action=="uninstall":
        return remove(game)
    manifest=verify_package(root)
    plan=diff(game,manifest,save)
    if data.exists():
        for pattern in ("records/*.json","verified/records/*.json","collections/*/ledger.json"):
            for path in data.glob(pattern):
                r=read(path)
                if r.get("schema",r.get("schema_version"))!=1 or r.get("pending",False):
                    raise ValueError("Newer ledger or pending operation")
    plan["profiles"]=[]
    for path in data.glob("**/settings.json"):
        settings=read(path)
        if settings.get("schema_version",1)!=1:
            raise ValueError("Unsupported settings schema")
        plan["profiles"].extend(p["id"] for p in settings.get("policy",{}).get("profiles",[]))
    if action=="check":
        return plan
    if action in ("pause","resume"):
        if not plan["previous"] or plan["previous"]["save_id"]!=save:
            raise ValueError("Confirm the installed save")
        pause(game,action=="resume")
        return dict(enabled=action=="resume")
    if action!="install":
        raise ValueError("Unsupported action")
    backup=root/"local"/"upgrades"/uuid.uuid4().hex
    backup.mkdir(parents=True)
    if data.is_dir():
        shutil.copytree(data,backup/"player")
    if plan["previous"]:
        for name in (*FILES,RECEIPT):
            target=backup/"installation"/name
            target.parent.mkdir(parents=True,exist_ok=True)
            shutil.copy2(child(game,name),target)
    with tempfile.TemporaryDirectory(prefix="autohouse-catalog-") as work:
        resources=Path(work)/"resources"
        catalog=Path(work)/"catalog.json"
        def run(name,*args):
            subprocess.run([sys.executable,"-X","utf8",root/"tools"/name,*args],check=True)
        run("Extract-Catalog.py","--archive",game/"resources.gpak","--output",resources)
        run("Build-Catalog.py","--resources",resources,"--build-id",str(manifest["game_build_id"]),"--output",catalog)
        binaries=root/"build/autohouse/Release"
        policy=dict(schema_version=1,save_id=save,protected_cat_ids=[],locked_furniture_instance_ids=[],
                    reviewed_management=save in ("steamcampaign01.sav","steamcampaign02.sav","steamcampaign03.sav"))
        payload=dict(zip(FILES,[(binaries/"version.dll").read_bytes(),INI.format(1).encode(),
                                (binaries/"AutoHouse.dll").read_bytes(),catalog.read_bytes(),json.dumps(policy).encode()]))
        return put(game,payload,manifest["revision"],save,plan["previous"])
