"""Portable Windows launcher and non-activating house shortcuts."""
import ctypes as C
from ctypes import wintypes as W
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time
import traceback
import uuid
import winreg

ROOT=Path(__file__).resolve().parents[1]
DATA=Path(os.environ["LOCALAPPDATA"])/"AutoHouse"
DATA.mkdir(exist_ok=True)
U=C.windll.user32
K=C.windll.kernel32
H=C.c_void_p
I=C.c_int
P=C.c_ssize_t
S=C.c_wchar_p


def api(lib,name,result,*args):
    fn=getattr(lib,name)
    fn.restype=result
    fn.argtypes=args
    return fn


def message(text,error=False):
    U.MessageBoxW(None,str(text),"AutoHouse",0x40000|(16 if error else 64))


def detect():
    roots=[]
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER,r"Software\Valve\Steam") as key:
            root=Path(winreg.QueryValueEx(key,"SteamPath")[0])
            roots.append(root)
            vdf=(root/"steamapps/libraryfolders.vdf").read_text(encoding="utf8")
            roots.extend(Path(x.replace("\\\\","\\")) for x in re.findall(r'"path"\s+"([^"]+)"',vdf))
    except OSError:pass
    roots.append(Path(os.environ.get("ProgramFiles(x86)","C:/Program Files (x86)"))/"Steam")
    for root in roots:
        game=root/"steamapps/common/Mewgenics"
        if (game/"Mewgenics.exe").is_file():return game.resolve()
    return ""


def closed():
    tasklist=Path(os.environ["SystemRoot"])/"System32/tasklist.exe"
    if b"mewgenics.exe" in subprocess.check_output([tasklist,"/FI","IMAGENAME eq Mewgenics.exe","/FO","CSV","/NH"],
                                                  creationflags=subprocess.CREATE_NO_WINDOW).lower():
        raise ValueError("请先正常退出游戏。")


def backup():
    src=Path(os.environ["APPDATA"])/"Glaiel Games/Mewgenics"
    if not src.exists():return
    dest=DATA/"backups"/(time.strftime("%Y%m%d-%H%M%S")+"-"+uuid.uuid4().hex[:6])
    def sizes(folder):
        return {p.relative_to(folder):p.stat().st_size for p in folder.rglob("*") if p.is_file()}
    before=sizes(src)
    shutil.copytree(src,dest)
    if sizes(dest)!=before or before!=sizes(src):raise ValueError("存档备份未通过核对，安装已停止。")
    return dest


def install(game,save,action):
    from house import install as installer
    closed()
    if action=="install":
        installer.operate(ROOT,game,"check",save,DATA)
        result=backup()
        closed()
    reply=installer.operate(ROOT,game,action,save,DATA)
    if reply.get("preserved"):raise ValueError("已保留外部修改文件，请核对安装目录。")
    return ("已安装。存档备份保存在 "+str(result) if result else "已安装。未发现现有存档。") if action=="install" else "已完成。"


def show():
    from house import install as installer
    from house.storage import read
    import threading
    U.SetProcessDPIAware()
    mutex=api(K,"CreateMutexW",H,H,I,S)(None,False,r"Local\AutoHousePlayer080")
    if not mutex or K.GetLastError()==183:
        message("启动器已在运行，请切回已有窗口。")
        return
    create=api(U,"CreateWindowExW",H,W.DWORD,S,S,W.DWORD,I,I,I,I,H,H,H,H)
    send=api(U,"SendMessageW",P,H,I,P,P)
    default=api(U,"DefWindowProcW",P,H,I,P,P)
    settext=api(U,"SetWindowTextW",I,H,S)
    text=api(U,"GetWindowTextW",I,H,S,I)
    display=api(U,"ShowWindow",I,H,I)
    enable=api(U,"EnableWindow",I,H,I)
    active=api(U,"GetForegroundWindow",H)
    position=api(U,"SetWindowPos",I,H,H,I,I,I,I,I)
    process=api(U,"GetWindowThreadProcessId",W.DWORD,H,C.POINTER(W.DWORD))
    rect=api(U,"GetWindowRect",I,H,C.POINTER(W.RECT))
    instance=api(K,"GetModuleHandleW",H,S)(None)
    font=api(C.windll.gdi32,"CreateFontW",H,*([I]*13),S)(-17,0,0,0,400,0,0,0,1,0,0,5,0,"Microsoft YaHei UI")
    class State:
        busy=False
        result=None
        server=None
        game=None
        connected=False
        minimized=False
    state=State()
    controls={}
    pages={21:"home",22:"rooms",23:"targets",24:"team",25:"settings"}
    def label(s):settext(controls[5],s)
    def game_path():
        buf=C.create_unicode_buffer(4096)
        text(controls[1],buf,len(buf))
        game=Path(buf.value.strip().strip('"')).resolve(strict=True)
        if not (game/"Mewgenics.exe").is_file():raise ValueError("请选择含 Mewgenics.exe 的游戏目录。")
        return game
    def run(game,save,action):
        try:state.result=(True,install(game,save,action))
        except Exception as exc:state.result=(False,str(exc))
    def connect(game,save):
        from Desk import Desk,Handler,ThreadingHTTPServer
        from types import SimpleNamespace
        import secrets
        logs=game/"mod_logs/autohouse-user"
        snapshot=logs/"live-house.json"
        h=read(snapshot)
        if not h.get("complete") or h.get("save_id")!=save:return
        ping=logs/"live-house-heartbeat.json"
        beat=read(ping)
        if (not beat["house_ready"] or beat["session_id"]!=h["source"]["session_id"]
                or not 0<=time.time()-ping.stat().st_mtime<8):return
        args=SimpleNamespace(bin=ROOT/"build/autohouse/Release",snapshot=snapshot,
            catalog=game/"mods/autohouse-user/catalog.json",previous=None,status=None,daily=None,live=True,data=DATA/"desk")
        desk=Desk(args)
        server=ThreadingHTTPServer(("127.0.0.1",0),Handler)
        server.host="127.0.0.1:"+str(server.server_port)
        server.key=secrets.token_urlsafe(32)
        server.desk=desk
        state.server=server
        state.pid=h["source"]["process_id"]
        threading.Thread(target=server.serve_forever,daemon=True).start()
        def daily():
            while state.server is server:
                time.sleep(3)
                if state.server is not server:return
                if not desk.lock.acquire(blocking=False):continue
                try:
                    if desk.ticket and time.monotonic()>desk.ticket[2]:desk.ticket=None
                    desk.run_daily()
                except Exception as e:desk.auto_status=str(e)[:120]
                finally:desk.lock.release()
        threading.Thread(target=daily,daemon=True).start()
        label("已连接猫舍。游戏右侧可打开各页，关闭启动器会结束托管。")
        enable(controls[16],True)
    def tick():
        if state.result:
            ok,msg=state.result
            state.result=None
            state.busy=False
            for n in (1,2,10,11,12,13,14):enable(controls[n],True)
            label(msg if ok else "未完成，请核对提示。")
            if not ok:message(msg,True)
        if not state.server and not state.busy and time.monotonic()>=state.next:
            state.next=time.monotonic()+3
            try:
                game=game_path()
                receipt=installer.read_receipt(game)
                if receipt and receipt["phase"]=="installed":
                    connect(game,receipt["save_id"])
            except (OSError,ValueError,KeyError):pass
        if not state.server:return
        hwnd=active()
        pid=W.DWORD()
        process(hwnd,C.byref(pid))
        box=W.RECT()
        if pid.value==state.pid and rect(hwnd,C.byref(box)) and not state.minimized:
            position(bar,-1,box.right-108,box.top+135,94,230,0x50)
        else:display(bar,0)
        heart=state.server.desk.a.snapshot.parent/"live-house-heartbeat.json"
        try:
            expired=time.time()-heart.stat().st_mtime>35 or read(heart)["session_id"]!=state.server.desk.s["source"]["session_id"]
        except (OSError,ValueError,KeyError):return
        if expired:
            display(bar,0)
            old,state.server=state.server,None
            old.shutdown()
            old.server_close()
            enable(controls[16],False)
            label("猫舍已断开。重新进屋后会自动连接。")
    def action(n):
        if n==17:
            state.minimized=not state.minimized
            settext(controls[17],"显示侧栏" if state.minimized else "隐藏侧栏")
        if n==16 or n in pages:
            if state.server:
                os.startfile("http://"+state.server.host+"/#"+state.server.key+"/"+pages.get(n,"home"))
            return
        if n not in (10,11,12,13,14) or state.busy:return
        game=game_path()
        save="steamcampaign0"+str(send(controls[2],0x147,0,0)+1)+".sav"
        if n==14:
            if not installer.read_receipt(game):raise ValueError("请先安装。")
            os.startfile("steam://rungameid/686060")
            label("请进入所选存档的猫舍，启动器将自动连接。")
            return
        if state.server:raise ValueError("请退出游戏并等待断开后再操作。")
        operation={10:"install",11:"pause",12:"resume",13:"uninstall"}[n]
        if n==13 and U.MessageBoxW(None,"仅移除安装清单中的文件，保留存档、设置与备份。","确认卸载",0x24)!=6:return
        state.busy=True
        label("正在核对游戏版本和安装文件，请稍候…")
        for i in (1,2,10,11,12,13,14):enable(controls[i],False)
        threading.Thread(target=run,args=(game,save,operation)).start()
    proc=C.WINFUNCTYPE(P,H,I,P,P)
    class Class(C.Structure):
        _fields_=[("style",W.UINT),("proc",proc),("cls",I),("wnd",I),("instance",H),
                  ("icon",H),("cursor",H),("brush",H),("menu",S),("name",S)]
    @proc
    def dispatch(hwnd,msg,w,l):
        try:
            if msg==273 and w>>16==0:
                action(w&65535)
                return 0
            if msg==275:
                tick()
                return 0
            if msg==16:
                if state.busy or (state.server and state.server.desk.lock.locked()):
                    message("请等待当前操作完成。")
                    return 0
                U.PostQuitMessage(0)
                return 0
        except Exception as exc:
            if msg==275:label(str(exc)[:150])
            else:message(exc,True)
            return 0
        return default(hwnd,msg,w,l)
    cls=Class(0,dispatch,0,0,instance,None,api(U,"LoadCursorW",H,H,H)(None,32512),16,None,"AutoHousePlayer080")
    if not U.RegisterClassW(C.byref(cls)):raise C.WinError()
    root=create(0,cls.name,"AutoHouse  0.8.0  ·  猫舍助手",0x00CA0000,150,120,620,410,None,None,instance,None)
    bar=create(0x08000088,cls.name,"AutoHouse",0x80000000,0,0,94,230,None,None,instance,None)
    if not root or not bar:raise C.WinError()
    def widget(n,kind,title,x,y,w,h,style=0,parent=None):
        handle=create(0,kind,title,0x50000000|style,x,y,w,h,parent or root,n,instance,None)
        if not handle:raise C.WinError()
        controls[n]=handle
        send(handle,0x30,font,1)
        return handle
    state.next=0
    widget(3,"STATIC","AutoHouse   /   猫舍助手     ·     公开试玩版",24,22,540,28)
    widget(4,"STATIC","游戏目录　·　Steam build 27561992",24,62,550,25)
    game=detect()
    widget(1,"EDIT",str(game),24,91,552,29,0x00800080)
    combo=widget(2,"COMBOBOX","",24,138,150,180,3)
    for i in range(1,4):
        entry=C.create_unicode_buffer(f"第 {i} 槽")
        send(combo,0x143,0,C.addressof(entry))
    selected=0
    if game:
        try:
            receipt=installer.read_receipt(game)
            if receipt:selected=int(receipt["save_id"][-5])-1
        except (OSError,ValueError,KeyError):pass
    send(combo,0x14e,selected,0)
    widget(10,"BUTTON","备份并安装",188,135,145,36)
    widget(14,"BUTTON","启动游戏",343,135,110,36)
    widget(16,"BUTTON","猫舍手册",464,135,112,36)
    enable(controls[16],False)
    for i,title in enumerate(("暂停","恢复","卸载","隐藏侧栏")):
        widget([11,12,13,17][i],"BUTTON",title,24+i*140,190,131,35)
    widget(5,"STATIC","选择常用存档后安装。游戏需处于关闭状态。已安装时进入猫舍即可连接。",24,245,550,68)
    widget(6,"STATIC","默认不托管房间。进入手册后可设置受管范围和每日任务。",24,323,550,30)
    for i,title in enumerate(("猫舍","分房家具","育种","出征","设置")):
        widget(21+i,"BUTTON",title,2,2+i*46,90,43,parent=bar)
    if "--ui-check" in sys.argv:
        assert send(combo,0x146,0,0)==3 and len(controls)>=15
        print("Launcher controls OK",len(controls),bool(game))
        return
    display(root,5)
    api(U,"SetTimer",H,H,H,I,H)(root,1,500,None)
    msg=W.MSG()
    while U.GetMessageW(C.byref(msg),None,0,0)>0:
        U.TranslateMessage(C.byref(msg))
        U.DispatchMessageW(C.byref(msg))


if __name__=="__main__":
    try:
        if "--check" in sys.argv:
            from house.install import verify_package
            print(verify_package(ROOT)["version"],bool(detect()))
        else:show()
    except Exception:
        (DATA/"launcher-error.log").write_text(traceback.format_exc(),encoding="utf8")
        message("启动失败，请查看 "+str(DATA/"launcher-error.log"),True)
