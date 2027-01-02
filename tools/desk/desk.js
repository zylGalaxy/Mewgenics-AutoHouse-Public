"use strict";
const $=id=>document.getElementById(id), key=location.hash.slice(1).split("/")[0];
const pages=[
["home","今日猫舍","M3 11 12 3 21 11M5 10v11h14V10M10 21v-7h4v7"],
["roster","全屋名册","M4 3h16v18H4zM1 7h5M1 12h5M1 17h5M10 8h6M10 13h6M10 17h4"],
["care","管理清单","M5 4h14v17H5zM9 2h6v5H9zM8 13l3 3 5-6"],
["targets","育种方案","M6 3c0 10 12 8 12 18M18 3c0 10-12 8-12 18M7 6h10M7 18h10M10 11h4"],
["rooms","分房与家具","M3 5h18v14H3zM11 5v14M11 12h10M8 10v3"],
["team","出征试选","M12 2 21 6v6q-1 6-9 10Q4 18 3 12V6zM8 11l3 3 5-6"],
["evolution","变异探索","M12 2v20M3 4q11 1 9 10Q2 13 3 4M21 8q-10 1-9 10Q22 18 21 8"],
["forecast","过夜模拟","M20 15A9 9 0 0 1 9 3a9 9 0 1 0 11 12M17 3v6M14 6h6"],
["history","变化与回执","M3 12a9 9 0 1 0 3-6L3 9M3 4v5h5M12 6v6l4 2"],
["settings","管理设置","M4 6h5m4 0h7M4 17h10m4 0h2M9 3h4v6H9zM14 14h4v6h-4z"]];
const rooms={Floor1_Large:"一楼大房",Floor1_Small:"一楼小房",Floor2_Large:"二楼大房",Floor2_Small:"二楼小房",Attic:"阁楼",AdventureBox:"冒险盒",HousePipe:"待交付"};
const words={confirmed_manual:"已核实手动送出",recheck_outside:"仍在屋外，请核对归位",still_present:"仍在舍内",missing_unconfirmed:"去向未知，不能确认成功",identity_conflict:"身份冲突",born:"新生",discovered:"首次发现",confirmed_dead:"确认死亡",healed:"伤愈",injury_increased:"伤势新增或加重",injury_reduced:"部分伤势减轻",injured:"新增伤势",returned:"冒险归来",room_changed:"房间变化",retired:"退休",expedition_eligible:"获得出征资格",expedition_eligible_off:"失去出征资格",protection:"新增保护",protection_off:"解除保护",
comfort_stops_breeding:"舒适度过低 · 停繁",crowding_fight_risk:"拥挤 · 打架风险",negative_health:"健康为负",fight_furniture:"打架家具",verified_enemies:"宿敌同房",mutual_hostility:"双方仇视记录同房",unknown_attributes:"房间属性未知",
unique:"唯一供体",no_source:"暂无供体",no_young_replacement:"缺少年轻替代",no_mate:"没有合适配偶",no_safe_room_or_unverified_pair:"缺少安全房或配对证据",seek_visitor:"寻找新来源",check_compatibility:"复核配对相容性",review_rooms:"复核房间",expand_first:"先扩繁",combine:"尝试组合",
pending_delivery:"待交付",absent_pending_return:"暂离待归还",boxed:"盒内",outside_resident:"屋外住户",visitor:"访客",collection:"收藏",long_term_breeding:"长期育种",defense:"守家",post_defense:"战后待确认",manual_room:"手动房",ineligible_or_unknown:"无资格或未知",not_eligible:"原生不合格",is_kitten:"幼猫",in_adventure_box:"已入盒",player_reserved:"玩家预约",computed_layout:"布局配对",require_all7:"非全七",reject_injured:"受伤",reject_defects:"缺陷",reject_disorders:"病症",
verified:"已核对",save_requested:"已请求保存",called_pending:"已调用待核对",not_called:"未调用",unknown_after_interrupt:"中断后待核对",reload_verified:"重载已核对",CleanPoop:"清粪",TrashDeadCat:"清理遗体",AcceptStray:"接收",MoveCat:"移房",DiscardLiveCat:"减员",population_disabled:"人口控制关闭",population_target:"超出目标",verify_save_and_identities:"先核对身份",resolve_donations:"先处理捐赠",donation_conflict:"捐赠有冲突",daily_limit:"达到当日上限",no_safe_candidate:"没有安全候选",not_owned:"尚未拥有",not_inherited:"不可遗传",unavailable:"当前不可用",eligible:"符合条件",unknown:"待核实",unverified_destination:"去向未核实",protected_or_unknown:"受保护或待核实",npc_hold:"捐赠暂留",advanced_discard_policy_disabled:"未授权此类处置",kitten:"幼猫",active_task:"任务保护",manual_protection:"手动保护",runtime_actual_task:"实际任务",asset_library_not_initialized:"珍贵库未初始化",excluded:"本轮排除",relocate_first:"优先移房",unknown_selection_input:"信息不完整",native_low_kinship_donor:"低亲缘供体",user_protected:"玩家保护",locked:"移动锁",not_all7:"非全七",birth_defect:"先天缺陷",task:"任务",planned_parent:"预定亲本",disorder:"病症",
Comfort:"舒适",Health:"健康",Evolution:"进化",Mutation:"变异",Stimulation:"刺激",Appeal:"吸引力",FoodStorage:"储粮",head:"头部",body:"身体",tail:"尾巴",mouth:"嘴部",texture:"毛皮",arms:"前肢",legs:"后肢",eyes:"眼睛",eyebrows:"眉毛",ears:"耳朵",active:"主动",passive:"被动",part:"变异",complete:"完整组合",safe:"疗养",manual:"手动",storage:"安置",breeding:"繁育",outcross:"引种",genetics:"保种",mutation:"变异",fight:"打架",mutation_fight:"变异与打架"};
const esc=x=>String(x??"").replace(/[&<>"']/g,c=>({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;","'":"&#39;"}[c]));
const tr=k=>esc(words[k]||k), room=k=>esc(rooms[k]||k||"屋外"), tag=(s,c="")=>`<span class="tag ${c}">${s}</span>`;
const btn=(s,action,val="",cl="flat",dis=false)=>`<button data-do="${action}" data-val="${esc(val)}" class="${cl}" ${dis?"disabled":""}>${s}</button>`;
const option=(x,label,current)=>`<option value="${esc(x)}" ${current===x?"selected":""}>${label}</option>`;
const check=(id,label,v)=>`<label><input id="${id}" type="checkbox" ${v?"checked":""}>${label}</label>`;
const num=(id,title,v,max=10000)=>`<label>${title} <input type="number" min="0" max="${max}" id="${id}" value="${esc(v??0)}"></label>`;
const field=id=>$(id).value, flag=id=>$(id).checked, number=id=>{let el=$(id);if(!el.checkValidity()||el.value==="")throw Error("请检查数字范围");return Number(el.value)};
const empty=message=>`<div class="empty">${message}</div>`;
const title=(heading,sub,action="")=>`<div class="title"><div><h1>${heading}</h1><p>${sub}</p></div>${action}</div>`;
const table=(heads,rows)=>`<div class="scroller"><table><thead><tr>${heads.map(h=>`<th>${h}</th>`).join("")}</tr></thead><tbody>${rows}</tbody></table></div>`;
const cell=(...args)=>`<tr>${args.map(a=>`<td>${a}</td>`).join("")}</tr>`;
let data,byId={},morning,page="home",rev,toast,query="",filter="all",compare=[],picked=[],reserved=[],excluded=[],send={},skip=false;
let selected=[],source="house",category="",side="",status="",kw="",offset=0,last,back=[],scheme="",groupRefs=[],itemFilter="",calculation=0;
let prefs={require_all7:true,reject_injured:true,reject_defects:true,reject_disorders:true};
const notice=s=>{clearTimeout(toast);$("notice").textContent=s;$("notice").hidden=false;toast=setTimeout(()=>$("notice").hidden=true,5200)};
async function api(op,params={}){
 let res=await fetch("/report",{method:"POST",headers:{"Content-Type":"application/json","X-Desk-Key":key},body:JSON.stringify({op,rev,...params})});
 if(!res.headers.get("content-type")?.includes("application/json"))throw Error("连接已失效，请从本机启动器重新打开");
 const out=await res.json();if(!res.ok)throw Error(out.error||"无法完成请求");return out
}
const main=html=>$("main").innerHTML=`<section>${html}</section>`;
function modal(name,body){$("popup").innerHTML=`<div class="title"><h2>${name}</h2>${btn("关闭 ×","close")}</div>${body}`;if(!$("popup").open)$("popup").showModal();$("popup").scrollTop=0}
const catName=id=>esc(byId[id]?.name||id);
const link=id=>btn(catName(id),"cat",id);
const badges=(items,cls="")=>items.map(t=>tag(tr(t),cls)).join(" ");
const portrait=c=>`<span class="avatar" style="--avatar:${["#e0a58b","#a7c8bc","#cfb1c3","#b7c2d8","#e6ca90"][Number(c.id)%5]}">${c.icon?`<img alt="" src="${c.icon}">`:'<svg><use href="#cat"/></svg>'}</span>`;
const skills=(c,k)=>[...new Set((c[k]||[]).map(x=>x?.id||x).filter(x=>x&&x!=="None"&&typeof x==="string"))];
const description=k=>esc(data.names[k]||k);
const showSkills=(c,k)=>skills(c,k).map(x=>`<span title="${esc(x)}">${description(x)}</span>`).join("、")||"—";
const catBadge=c=>!c.alive?tag("遗体"):c.stray?tag("访客","gold"):c.injured?tag("受伤","alert"):c.kitten?tag("幼猫","good"):c.retired?tag("退休"):c.disposal_blocked?tag("保护","gold"):c.expedition_eligible?tag("可出征","good"):"";
const card=(c,action="cat",marked=false)=>btn(`<span class="mini">${portrait(c)}<div><b>${esc(c.name)}</b><small>#${esc(c.id)} · ${room(c.room_id)}</small></div></span>${marked?tag("✓ 已选","good"):catBadge(c)}`,action,c.id,"catrow "+(marked?"chosen":""));
const stat=(c,k)=>`<div class="stats">${["力量","敏捷","体质","智力","速度","魅力","幸运"].map((n,i)=>`<div><small>${n}</small><b>${esc(c[k]?.[i]??"?")}</b></div>`).join("")}</div>`;
function toggle(a,v,limit=Infinity){if(a.includes(v))a.splice(a.indexOf(v),1);else if(a.length>=limit)throw Error("已达到可选数量");else a.push(v)}
function apply(d){
 data=d;prefs={...prefs,...d.team_filters};rev=d.rev;defense=false;byId=Object.fromEntries(d.cats.map(c=>[c.id,c]));morning=null;send={};skip=false;excluded=[];picked=[];compare=compare.filter(k=>byId[k]);
 $("stamp").innerHTML=`<b>第 ${d.day} 天</b><span>${d.online?"现场观察":"归档预览"}</span>`;
 $("counters").innerHTML=`<b>${d.cats.filter(c=>c.alive&&!c.stray).length}<span>住户</span></b><b>${d.food} / ${d.capacity}<span>猫粮</span></b><b>${d.coins}<span>金币</span></b><b>${d.appeal}<span>吸引力</span></b>`;
 $("source").innerHTML=`<b>● ${d.edition==="user"?"用户版":"开发者版"}</b><br>${esc(d.save)}<br>版本 ${esc(d.build)} · 观察 ${d.version}`;
}
async function getMorning(){
 if(morning)return morning;
 const current=rev;const fresh=await api("morning",{exclude:excluded,send,skip});
 if(current!==rev)throw Error("已刷新，请重新查看");return morning=fresh
}
function navigate(p){page=p;window.scrollTo(0,0);return render()}
async function render(){
 const serial=++calculation;
 $("nav").innerHTML=pages.map(([k,name,path],i)=>([0,3,7].includes(i)?`<small>${i===0?"日常":i===3?"规划":"档案"}</small>`:"")+btn(`<svg viewBox="0 0 24 24"><path d="${path}"/></svg>${name}`,"go",k,page===k?"active":"")).join("");
 if(["home","care","rooms"].includes(page)&&!morning){main('<div class="loading">正在核对房间与保护…</div>');await getMorning();if(serial!==calculation)return}
 return ({home,roster,care,targets,rooms:layout,team,evolution,forecast,history:historyPage,settings})[page]()
}
const roof=`<svg viewBox="0 0 580 112" aria-hidden="true"><path d="M0 90Q40 65 95 80L140 43 180 76 195 72V42L215 24 247 59 372 78 401 64 454 79 484 44 505 80 580 48V112H0" fill="#727e76" opacity=".5"/>
<circle cx="513" cy="40" r="24" fill="#ffe7a6"/><path d="M483 43h62m-51 6h33" stroke="#a9b6a6" stroke-width="4"/>
<path d="M385 60l-2-39 32-1 2 56" stroke="#403331" stroke-width="4" fill="#916756"/><path d="M382 21l36-2" stroke="#55433b" stroke-width="9"/>
<path d="M9 110 213 19 307 16 567 105 569 112 10 114Z" fill="#57433a" stroke="#352c29" stroke-width="5" stroke-linejoin="round"/>
<path d="M37 107 221 36 317 34 538 107 M90 108 237 53 317 52 490 109 M134 109 235 72 321 70 438 108" fill="none" stroke="#866a55" stroke-width="9"/>
<path d="M198 108 199 67 269 23 345 67 344 110" fill="#ba9166" stroke="#45352e" stroke-width="4"/><path d="M188 69 268 16 358 70" stroke="#302a29" fill="none" stroke-width="9" stroke-linejoin="round"/>
<circle cx="271" cy="77" r="30" fill="#473930" stroke="#f3d395" stroke-width="4"/><use href="#cat" width="48" height="45" x="246" y="58" color="#f6ce83"/>
<path d="M408 21q24-9 40 0t30-3M437 31q9-7 24 0" stroke="#777d71" stroke-width="2" fill="none"/></svg>`;
function emergencyNotice(){
 const e=morning?.overnight?.food?.emergency_cleanup_review;
 if(!e)return "";
 const present=[e.placed_poop&&("粪便 "+e.placed_poop+" 处"),e.bodies_in_rooms&&("遗体 "+e.bodies_in_rooms+" 具")].filter(Boolean);
 return `<div class="line" data-emergency><strong class="alert">今晚预计缺粮 ${e.shortfall} 份，请先补粮</strong>
 <p>房内有${present.join("、")}。持续缺粮时猫可能吃这些东西求生，仍有生病和死亡风险。建议先复核，暂缓清理。</p>
 <small>没有更改清理开关，也没有把应急来源计入库存。</small></div>`;
}
function home(){
 const n=morning.overnight;if(!n)throw Error("成员身份有冲突，请核对存档");
 const residents=data.cats.filter(c=>c.alive&&!c.stray), hurt=residents.filter(c=>c.injured), kids=residents.filter(c=>c.kitten);
 const order=["Attic","Floor2_Large","Floor2_Small","Floor1_Large","Floor1_Small"];
 const drawing=Object.entries(n.rooms).sort(([a],[b])=>order.indexOf(a)-order.indexOf(b)).map(([id,r])=>{
 const a=data.rooms.find(x=>x.id===id).effective_attributes;
 return btn(`<div class="between"><strong>${room(id)}</strong>${!r.managed?tag("手动"):r.prevent_breeding?tag("禁育","alert"):a.Comfort<=-10?tag("停繁","alert"):a.Comfort<0?tag("拥挤","alert"):tag("受管","good")}</div><div class="row"><b class="big">${r.observed}</b> <small>占位</small> ${r.injured.length?tag(r.injured.length+" 受伤","alert"):""}</div><div class="row"><span>舒适 <b>${Math.round(a.Comfort)}</b></span><span>健康 <b>${Math.round(a.Health)}</b></span><span>刺激 <b>${Math.round(a.Stimulation)}</b></span></div>`,"room",id,(id==="Attic"?"attic ":a.Comfort<=-10?"hot ":"cool ")+(a.Comfort<0&&a.Comfort>-10?"warm":""))
 }).join("");
 const issue=(num,what,act,val,color)=>`<div class="line between"><div><b class="big ${color||""}">${num}</b>　${what}</div>${btn("查看 ›",act,val)}</div>`;
 const events=Object.entries(data.unread).reverse();
 main(title("今天的猫舍","点开房间查看成员与风险。房间内的遗体仍计入占位。",btn("检查过夜风险 ›","go","rooms","main"))+`<div class="split"><div class="stack"><div class="sky"><div class="caption">全 屋 视 图</div>${roof}<div class="house">${drawing}</div></div>
 <div class="paper between"><div><h3>${Object.keys(data.collection.members||{}).length} 只收藏 · ${data.tasks.protected_ids?.length||0} 只任务保护</h3><small>${data.collection.ready?"收藏台账已核对":"收藏台账待核对"} · ${data.tasks.ready?"已读取任务":"本次未载入任务"}</small></div>${btn("查名册","go","roster")}</div></div>
 <div class="stack"><div class="paper"><div class="between"><h2>需要留意</h2>${tag("第 "+data.day+" 天","gold")}</div>
 ${emergencyNotice()}${issue(hurt.length,"伤猫","filter","hurt","alert")}${issue(kids.length,"幼猫","filter","baby","good")}${issue(data.cats.filter(c=>c.stray).length,"访客","filter","stray")}${issue(data.cats.filter(c=>!c.alive).length,"遗体","filter","dead")}
 </div><div class="paper"><div class="between"><h2>变化记录</h2>${btn("全部 ›","go","history")}</div>
 ${events.slice(0,4).map(([k,x])=>`<div class="line between">${link(x.id)} ${tag(tr(x.kind),x.kind==="confirmed_dead"?"alert":"good")}</div>`).join("")||empty("本次没有未读变化")}<small>${events.length} 条未读</small></div></div></div>`)
}

const current=()=>data.cats.filter(c=>c.alive&&!c.stray);
const filterNames={all:"全部",resident:"住户",hurt:"受伤",baby:"幼猫",retired:"退休",star:"收藏",protect:"受保护",born:"新生",healed:"伤愈",injury_increased:"伤势新增或加重",injury_reduced:"部分伤势减轻",returned:"归来",eligible:"可出征",dead:"遗体",stray:"访客",outside:"屋外",donation:"捐赠暂留"};
function match(c){
 if(query&&!String([c.name,c.id,...["active_skill_slots","passive_slots"].flatMap(k=>skills(c,k).flatMap(x=>[x,data.names[x]]))]).toLowerCase().includes(query.toLowerCase()))return false;
 const tests={all:true,resident:c.alive&&!c.stray,hurt:c.alive&&c.injured,baby:c.alive&&c.kitten,retired:c.retired,star:!!data.collection.members?.[c.id],protect:c.disposal_blocked||c.user_protected||data.tasks.protected_ids?.includes(c.id),eligible:c.alive&&!c.stray&&c.expedition_eligible,dead:!c.alive,stray:c.stray,outside:!c.stray&&!c.room_id,donation:!!morning?.donations.holds[c.id]};
 return tests[filter]??(filter===c.room_id||c.events.includes(filter))
}
function roster(){
 main(title("全屋名册","点开猫卡查看详情，可同时对比最多四只。",btn("并排比较 · "+compare.length,"compare","","main",compare.length<2))+
 `<div class="toolbar"><input type="search" id="search" placeholder="查名字、编号、主动或被动技能" value="${esc(query)}"><select id="filter">${Object.entries(filterNames).map(([k,n])=>option(k,n,filter)).join("")}${data.rooms.map(r=>option(r.id,room(r.id),filter)).join("")}</select>${btn("清除","filter","all")}</div>
 <div class="between strip"><div id="hits"></div><div class="row">${compare.map(id=>btn(catName(id)+" ×","choose",id)).join("")}</div></div><div id="cats" class="catlist"></div>`);
 function draw(){const list=data.cats.filter(match);$("hits").textContent="共 "+list.length+" 只";$("cats").innerHTML=list.map(c=>card(c,"cat",compare.includes(c.id))).join("")||empty("没有匹配。试试清除筛选。")}
 $("search").oninput=e=>{query=e.target.value.trim();draw()};$("filter").onchange=e=>{filter=e.target.value;draw()};draw()
}
function sheet(c){
 return `<div class="paper"><div class="between"><span class="mini">${portrait(c)}<div><h2>${esc(c.name)}</h2><small>#${esc(c.id)} · ${room(c.room_id)} · ${c.age??"?"} 天</small></div></span>${catBadge(c)}</div>
 <h3>基础属性 · 育种</h3>${stat(c,"base_stats")}<h3>当前属性 · 出征</h3>${stat(c,"effective_stats")}
 ${[["主动","active_skill_slots"],["被动","passive_slots"],["病症","disorder_slots"]].map(([label,k])=>`<div class="line"><b>${label}</b>　${showSkills(c,k)}</div>`).join("")}
 ${c.injured?`<div class="line">伤势　${(c.injuries||[]).map(i=>esc((i.name["zh-cn"]||i.name.en||"伤势 #"+i.index).replaceAll("\u200b",""))+" × "+esc(i.count)).join("、")||"种类待核对"}</div>`:""}
 ${c.retired?`<div class="line">退休状态　${({ordinary:"普通退休",super:"超级退休",ultra:"超级退休"})[c.retirement_kind]||"已退休，类型未核实"}</div>`:""}
 <div class="line">原生繁殖　${yes(c.breeding_eligible)}　冒险　${yes(c.expedition_eligible)}　守家　${yes(c.defense_eligible)}</div>
 <div class="line">双亲　${[c.parent.parent_a,c.parent.parent_b].map(k=>k&&byId[k]?link(k):esc(k||"未知")).join("　")}</div>
 <div class="pillbar">${[c.collection_guard,c.user_protected?"locked":"",data.tasks.protected_ids?.includes(c.id)?"active_task":"",c.holds?.breeding?"long_term_breeding":"",c.holds?.batch?"defense":""].filter(Boolean).map(t=>tag(tr(t),"gold")).join("")}</div></div>`
}
const yes=x=>x===true?tag("是","good"):x===false?tag("否"):tag("未知","gold");
function cat(id){
 let c=byId[id];if(!c)throw Error("此成员暂未出现在当前观察中");
 const m=data.collection.members?.[id],live=data.online&&data.collection.ready;
 modal("成员档案",sheet(c)+`<div class="toolbar" style="margin-top:16px">${btn(compare.includes(id)?"移出比较":"加入比较","choose",id,"main")}${btn("导入育种方案","import",id,"flat",!c.alive||c.stray)}${btn("查看房间","room",c.room_id,"flat",!rooms[c.room_id])}</div>
 <details><summary>左右部位与缺陷</summary><div class="pillbar">${(c.physical_parts||[]).map(p=>tag(esc(p.slot)+" · "+p.part_id,p.birth_defect?"alert":"")).join("")}</div></details>
 <fieldset><legend>${m?"★ 已收藏":"☆ 收藏与留用"}</legend><div class="stack">
 <textarea id="note" placeholder="记录这只猫的故事" maxlength="500" ${!live?"disabled":""}>${esc(m?.note||"")}</textarea>
 <div class="row">${check("lockCat","锁定移动",m?.move_lock)}${btn(m?"更新收藏":"加入收藏","saveStar",id,"main",!live)}${m?btn("取消收藏","removeStar",id,"flat",!live):""}</div>
 ${c.alive&&!c.stray?`<div class="row">${check("defend","下场守家",!!c.holds?.batch)}${check("holdBreed","长期育种",c.holds?.breeding)}${btn("登记留用","hold",id,"flat",!live)}${Object.keys(c.holds||{}).length?btn("解除留用","resume",id,"flat",!live):""}${c.holds?.batch?btn("守家结束","end",id,"flat",!live):""}</div>`:""}
 <small>${live?"收藏不自动锁定移动。守家结束后仍保留，待你决定。":"归档只读。连接实时猫舍才可编辑收藏与留用。"}</small></div></fieldset>`)
}
function roomSheet(id){
 const r=morning.overnight.rooms[id],a=data.rooms.find(x=>x.id===id).effective_attributes;
 const cats=data.cats.filter(c=>c.room_id===id);
 modal(room(id)+" · "+r.observed+" 个占位",`<div class="pillbar">${Object.entries(a).map(([k,v])=>tag(tr(k)+" "+Math.round(v*100)/100)).join("")}</div>
 <p>${badges(r.risks,"alert")||tag("未发现已知风险","good")} ${tag(r.managed?"受管":"手动房")} ${tag(r.allowed_for_protected?"允许安置保护猫":"不作疗养")} ${r.prevent_breeding?tag("禁育"):''}</p>
 ${(r.mutual_hostility||[]).map(([a,b])=>`<div class="line">互相仇视 · ${link(a)} 和 ${link(b)}<p>双方的仇视目标均指向对方。请考虑分房，实际冲突仍取决于游戏结算。</p></div>`).join("")}
 <div class="line">预计空位 ${r.free} · 可用疗养位 ${r.care_places} · 移房后舒适 ${r.comfort??"未知"}</div>
 <div class="catlist">${cats.map(c=>card(c)).join("")}</div>`)
}
function impacts(before,after){
 if(!before||!after)return "";
 let rows=[];
 for(const [goal,route] of Object.entries(before.routes||{}))for(const [trait,old] of Object.entries(route)){
  const now=after.routes[goal][trait];if(!now)continue;
  const delta=k=>old[k].length+" → "+now[k].length;
  if(JSON.stringify(old)!==JSON.stringify(now))rows.push(cell(esc(goal),tr(trait),delta("holders"),delta("breeders"),delta("young"),old.pairs+" → "+now.pairs))
 }
 return rows.length?table(["目标","性状","持有","供体","年轻","配对"],rows.join("")):'<small>目标供体没有变化。</small>'
}
function care(){
 const m=morning,n=m.donations,ids=Object.keys(n.holds),options=data.config.husbandry?.donations?.selected||[];
 const heads=[["人口",m.before],["预计剩余",m.after],["待复核",m.actions.length],["仍超出",m.remaining]];
 const targeted=m.actions.map(a=>a.subject_id);
 main(title("管理清单","本页不会代捐。只有专用副本能通过单独的二次确认执行减员。",btn("管理设置","go","settings","main"))+
 `<div class="grid" style="grid-template-columns:repeat(4,minmax(0,1fr));margin-bottom:18px">${heads.map(([k,v])=>`<div class="paper"><small>${k}</small><div class="big">${v}</div></div>`).join("")}</div>
 <div class="stack">
 ${data.followup?`<div class="paper"><h2>捐赠后重读</h2>${Object.entries(data.followup.findings).map(([id,outcome])=>`<p>#${esc(id)}　${tr(outcome)}</p>`).join("")}<small>先前名单已作废。原版送出不占丢弃额度。</small></div>`:""}
 <div class="paper"><div class="between"><h2>捐赠暂留</h2>${tag(ids.length+" 个身份")}</div>
 <p>${n.status==="disabled"?"未开启捐赠。":n.status==="no_npc_selected"?"未选择捐赠对象。":options.map(o=>tag(esc(o)+" · "+(n.accepting?.[o]===false?"当前不接收":n.accepting?.[o]===true?"原生条件匹配 "+n.counts[o]+(Number.isInteger(n.progress[o])?" · 进度 "+n.progress[o]:""):"资格待核对"),"gold")).join("　")}</p>
 ${n.status==="review"&&!ids.length?`<p id="noRecipients">${options.length&&options.every(o=>n.accepting?.[o]===false)?"已选 NPC 当前均不接收。偏好已保留，开放后再复核。":"当前没有待复核的捐赠对象。"}</p>`:""}
 <small>只有原生资格已核实的成员才能选去向。没有证据时保留待核对，需在游戏中亲自送出。</small>
 ${Object.keys(send).length?`<div class="line">${impacts(m.donors_before,n.donors_after)}<p>出征后备 ${m.reserves_before.expedition} → ${n.reserves_after.expedition}，受保护的守家成员不可勾选。</p>${Object.entries(n.conflicts).map(([id,v])=>tag(esc(id)+" · "+tr(v),"alert")).join("")}</div>`:""}
 ${ids.length?`<div class="scroller" style="max-height:290px">${table(["成员","去向","状态","本批手动处理"],ids.map(id=>cell(link(id)+" "+room(byId[id]?.room_id),Object.keys(n.holds[id]).map(esc).join(" / "),n.protected?.[id]?tag(tr(n.protected[id]),"alert"):badges([...new Set(Object.values(n.holds[id]))]),`<select class="recipient" data-id="${id}" ${n.protected?.[id]?"disabled":""}>${option("","暂不送出",send[id])}${Object.keys(n.holds[id]).filter(k=>n.holds[id][k]==="eligible").map(k=>option(k,k,send[id])).join("")}</select>`)).join(""))}</div>
 <div class="line between">手动送出后预计 ${n.after} 只 · 冲突 ${Object.keys(n.conflicts).length} ${btn(skip?"恢复捐赠复核":"本轮跳过捐赠，仍暂留","skip")}</div>`:""}</div>
 <div class="paper"><div class="between"><h2>减员复核</h2>${tag(tr(m.reason),"gold")}</div>
 ${targeted.map(id=>`<div class="line between">${link(id)}${room(byId[id].room_id)}${btn("排除并重算","exclude",id)}</div>`).join("")||empty("本次没有待确认的减员")}
 <div class="pillbar">${excluded.map(id=>btn("恢复 "+catName(id),"exclude",id)).join("")}</div>
 <p>今日已用 ${data.record.completed??"待核对"} · 上限 ${data.config.max_daily_disposals??0}</p>
 ${impacts(m.donors_before,m.donors_after)}
 ${data.qa?btn("核对测试存档与原生名单","qaReview","","main",!!Object.keys(send).length):""}
 <details><summary>跳过的成员及原因（${Object.keys(m.skipped).length}）</summary>${Object.entries(m.skipped).map(([id,why])=>`<div class="line between">${link(id)}${tr(why)}</div>`).join("")}</details></div>
 <div class="paper"><h2>全屋清理与受管房接收</h2>${emergencyNotice()}<p>可清理遗体 ${(m.cleanup_preview||[]).filter(x=>x.kind==="TrashDeadCat").length} 具，粪便 ${(m.cleanup_preview||[]).filter(x=>x.kind==="CleanPoop").length} 处。手动房不参与。</p>
 ${(m.adoptions||[]).map(a=>`<div class="line">${link(a.subject_id)} → ${room(a.target_room)}</div>`).join("")||'<small>本次无自动接收建议</small>'}</div></div>`)
}
function targets(){
 main(title("育种方案","同一部位任选其一，跨部位和技能需同时具备。选择会在切换来源时保留。",btn("返回上次筛选","back","","flat",!back.length))+
 `<div class="split"><div><div class="pillbar">${Object.entries({house:"猫舍组合",catalog:"全目录",cat:"从猫导入",groups:"共享组",saved:"已保存",global:"全局"}).map(([k,v])=>btn(v,"source",k,k===source?"active":"flat")).join("")}</div>
 <div class="toolbar"><input id="kw" type="search" placeholder="中文名、原生 ID、效果或组内单项" value="${esc(kw)}">${btn("清空筛选","clear")}</div>
 <div class="toolbar"><select id="category">${["","active","passive","part","head","body","tail","mouth","texture","arms","legs","eyes","eyebrows","ears"].map(x=>option(x,tr(x)||"全部类别",category)).join("")}</select>
 <select id="side">${["","arm_left","arm_right","leg_left","leg_right","ear_left","ear_right","eye_left","eye_right","brow_left","brow_right"].map(x=>option(x,x?({"arm":"前肢","leg":"后肢","ear":"耳朵","eye":"眼睛","brow":"眉毛"}[x.split("_")[0]]+(x.endsWith("left")?" · 左":" · 右")):"不限左右",side)).join("")}</select>
 <select id="status">${Object.entries({"":"全部来源",owned:"已拥有",available:"可繁殖",missing:"缺供体"}).map(([x,n])=>option(x,n,status)).join("")}</select></div><div id="matches"></div></div>
 <div class="paper sticky"><div class="between"><h2>目标篮</h2>${btn("重置","reset")}</div><input style="width:100%" id="scheme" value="${esc(scheme)}" placeholder="给组合命名" maxlength="64"><div id="selection"></div></div></div>`);
 $("scheme").oninput=e=>scheme=e.target.value;
 for(let id of ["side","category","status"])$(id).onchange=()=>{category=field("category");side=field("side");status=field("status");offset=0;search()};
 $("kw").oninput=e=>{kw=e.target.value;offset=0;clearTimeout(window.timer);window.timer=setTimeout(search,230)};
 basket();return search()
}
function basket(){
 $("selection").innerHTML=`<div class="pillbar">${selected.map(k=>btn(description(k.split("/")[1])+" ×","trait",k,"chosen")).join("")||"<small>从左侧选择条目或同猫组合。</small>"}</div>
 ${groupRefs.length?`<small>引用组　${groupRefs.map(esc).join("、")}</small>`:""}
 <div class="row">${btn("查供体","checkGoal","","main",!selected.length)}${btn("保存方案","saveProfile","","flat",!selected.length)}${btn("存为组","saveGroup","","flat",!selected.length)}</div>
 <div class="line" style="margin-top:16px"><small>普通方案不会自动登记任务、改变遗传或加入珍贵库。</small></div><div id="goals"></div>`
}
let searching=false,again=false;
async function search(){
 if(page!=="targets")return;
 if(searching){again=true;return}
 searching=true;
 try{
 $("matches").innerHTML='<div class="loading">检索本机目录…</div>';
 const results=await api("browse",{view:{source,query:kw,category,side,status,offset}});
 if(page!=="targets"||again)return;last=results;
 $("matches").innerHTML=`<div class="between strip"><b>${results.total} 项</b><small>${results.holders} 只持有 · ${results.donors} 只供体</small></div>
 ${results.items.map((i,n)=>`<div class="paper" style="margin-bottom:10px"><div class="between"><b>${esc(i.name||"无已知特征")}</b>${btn(i.source==="groups"?"引用此组":"整组加入","add",String(n))}</div>
 <small>${i.holders.length} 只持有 · ${i.donors.length} 只可用　${i.holders.slice(0,4).map(catName).join("、")}</small>
 <div class="pillbar">${i.members.map(k=>{const d=results.details[k];return btn(esc(d.name)+(selected.includes(k)?" ✓":""),"trait",k,selected.includes(k)?"chosen":"flat",!d.inheritable)}).join("")}</div>
 <details><summary>来源与效果</summary>${i.members.map(k=>{let d=results.details[k];return `<div class="line"><b>${esc(k)}</b> · ${d.inheritable?"可作遗传目标":"不直接遗传"}<p>${esc(d.effect||"无已核实的目录描述")}</p><small>原生 ${Object.keys(d.display).map(esc).join(" / ")||"—"} · 左右 ${Object.keys(d.sides).map(esc).join(" / ")||"—"} · 供体 ${d.donors.length}</small><div class="pillbar">${d.donors.map(link).join("")}</div></div>`}).join("")}</details>${i.source==="groups"?btn("删除共享组","delGroup",i.name):""}</div>`).join("")||empty("没有匹配，清空筛选仍保留目标。")}
 <div class="between">${btn("上一页","prev","","flat",offset===0)}${btn("下一页","next","","flat",offset+100>=results.total)}</div>`
 }catch(e){notice(e.message)}finally{searching=false;if(again){again=false;search()}}
}
async function goal(){
 $("goals").innerHTML='<div class="loading">核对亲本…</div>';
 const r=await api("goal",{members:selected});
 if(!$("goals"))return;
 $("goals").innerHTML=`<h3>整组命中 ${r.complete.holders.length} 只</h3><small>${r.scattered?"性状分散，尚未集中到同一只猫。":"可繁殖 "+r.complete.breeders.length+" 只"}</small>${r.targets.map(t=>`<div class="line"><strong>${esc(t.trait)} · ${t.sources.breeders.length} 只</strong><p>年轻替代 ${t.sources.young.length} · 独立配对 ${t.sources.pairs}</p><div class="pillbar">${badges(t.reasons,"alert")}</div>下一步　${tr(t.next)}${t.pairs.slice(0,2).map(p=>`<p>${p.parents.map(catName).join(" × ")} → ${room(p.room)} · 移动 ${p.moves.length} 只</p>`).join("")}</div>`).join("")}`
}

function approval(r){
 if(!r.ticket)return "<p>当前仅供预览，未提交任何动作。</p>";
 return '<p>执行会改变当前存档。中断后先刷新，核对已完成的步骤。</p>'+btn("确认执行本次清单","execute",r.ticket,"main")
}
function controls(){
 if(!data.management)return "";
 return `<div class="paper"><div class="between"><h2>猫舍托管</h2>${btn("预览清理","clean")}</div>
 <div class="toolbar">${check("autoClean","每日清粪",data.automation.includes("clean"))}${check("autoPlan","每日分房",data.automation.includes("plan"))}${btn("应用本次托管","auto")}</div>
 <small>仅本次游戏与助手同时运行时生效，次日起每天一次，限受管房间。自动分房最多移动五只。遗体仅手动确认。 ${esc(data.auto_status)}</small></div>`
}
function layout(){
 const n=morning.overnight;
 const roomRows=Object.entries(n.rooms).map(([id,r])=>cell(btn(room(id),"room",id),r.observed+" → "+r.projected,r.comfort??"?",r.health??"?",r.care_places,r.allowed_for_protected?tag("可安置","good"):tag(r.managed?"限普通猫":"手动房"),badges(r.risks,"alert")||tag("未见风险","good"))).join("");
 main(title("分房与家具","显示实际占位和拟移房后的变化。只在按下计算按钮时搜索。",btn("分房预览","plan","","main",!data.has_catalog))+
 `<div class="stack">${controls()}<div class="paper">${data.edition==="user"?check("separate","手动分房时尝试分开不同变异目标",false):""}${table(["房间","占位","预计舒适","健康","疗养空位","玩家许可","环境风险"],roomRows)}
 <div class="between line"><b>伤幼猫仍缺 ${n.care_shortage} 个疗养位置</b>${btn("调整托管范围","go","settings")}</div>
 <details><summary>建议去向与待核对名单 · ${Object.keys(n.attention).length} 只</summary>${table(["成员","原房","处置建议","其他可用房间"],Object.entries(n.attention).map(([id,r])=>cell(link(id),room(r.original),r.manual_or_locked?"手动处理":r.suggested?room(r.suggested):"暂无安全位",r.alternatives.map(room).join("、")||"—")).join(""))}</details>
 <details><summary>屋外、入盒和待归还 · ${Object.keys(n.outside).length} 只</summary>${Object.entries(n.outside).map(([id,k])=>`<p>${link(id)}　${tr(k)}　${n.return_options[id]?.origin?room(n.return_options[id].origin):""}　${n.return_options[id]?.alternatives?.map(room).join("、")||""}</p>`).join("")}</details>
 </div><div class="paper"><h2>调整家具</h2>
 <div class="toolbar"><select id="scope">${[["single","只放一件"],["caps","只动瓶盖"],["small","局部调整 · 最多四件"],["room","指定房间 · 最多十二件"],["full","全屋重排 · 最多十六件"]].map(([k,v])=>option(k,v,"single")).join("")}</select>
 <select id="fRoom">${data.config.planner.rooms.filter(r=>r.role!=="manual").map(r=>option(r.id,room(r.id))).join("")}</select>
 <select id="piece" style="flex:1">${data.furniture.filter(f=>!f.room&&!f.locked&&!f.held&&!f.effects_raw?.length&&f.type!=="poop").map(i=>option(i.id,esc(i.name)+" #"+i.id+"　"+Object.entries(i.effects).map(([k,v])=>tr(k)+(v>0?"+":"")+v).join(" "))).join("")}</select>${btn("计算摆放","furniture","","main")}</div>
 <div class="line">${check("localOnly","本轮只看允许安置保护猫的受管房，不移猫",true)}</div><small>先核实现有家具和受管范围。收放途中储粮容量不得低于现有库存。中断后请刷新重新计算。</small>
 <details class="line"><summary>特殊家具 · ${data.furniture.filter(i=>i.effects_raw?.length).length} 件在手</summary>
 <p>按实际库存和房间规则列出可核对的选择。已放置的家具先收回再重新计算。未知或高风险效果保持原位。</p>
 ${(data.specials||[]).map(({title,note,action:a},i)=>`<div class="line"><b>${esc(title)} #${esc(a.subject_id)}</b><p>${esc(note)}</p>${btn((a.kind==="StoreFurniture"?"从房间收回 · ":"摆入 · ")+room(a.room_id),"special",i)}</div>`).join("")||"没有可安排的特殊家具，请检查仓库、房间托管和繁育许可。"}</details>
 <div class="line toolbar"><input id="findItem" type="search" placeholder="搜索家具、编号或房间"><span>共 ${data.furniture.length} 件</span></div><div id="items" class="scroller" style="max-height:340px"></div></div></div>`);
 const piece=$("piece"),run=document.querySelector('[data-do="furniture"]');
 const note=document.createElement("small");note.id="inventoryNotice";run.parentElement.after(note);
 function reflectScope(){
  const single=field("scope")==="single",missing=single&&!piece.options.length;
  $("fRoom").hidden=field("scope")!=="room";
  piece.hidden=!single;
  piece.disabled=!single||missing;
  run.disabled=missing;
  note.textContent=missing?"仓库没有可单独摆放的未锁定家具。可切换到局部调整，复核已摆放的家具。":"";
 }
 $("scope").onchange=reflectScope;reflectScope();
 function items(){const q=field("findItem").toLowerCase();$("items").innerHTML=table(["实例","名称","位置","属性"],data.furniture.filter(i=>[i.id,i.name,i.type,room(i.room)].join(" ").toLowerCase().includes(q)).map(i=>cell("#"+esc(i.id),esc(i.name)+(i.locked?" · 锁定":i.type==="poop"?"":btn(i.held?"解除锁定":"锁定","lockPiece",i.id)),i.room?room(i.room):"背包",[...Object.entries(i.effects).map(([k,v])=>tr(k)+" "+esc(v)),...(i.effects_raw||[]).map(e=>tr(e.id))].join("　")||"—")).join(""))}
 $("findItem").oninput=items;items()
}
async function compute(op){
 const params=op==="forecast"?{days:+field("days"),hazard:number("hazard")/100,supply:number("supply"),period:number("period"),refill:number("refill")}:op==="furniture"?{scope:field("scope"),room:field("fRoom"),id:field("piece"),local_only:flag("localOnly")}:{separate:!!$("separate")?.checked};
 const kind={plan:"分房预览",furniture:"家具预览",forecast:"模拟结果"}[op];
 modal(kind,'<div class="loading">正在使用当前观察计算，关闭窗口不会提交任何动作。</div>');
 try{
 const r=await api(op,params);if(!$("popup").open)return;
 if(op==="forecast"){
 modal(kind,table(["情景","完成率","实际覆盖夜数","提前缺粮","留屋均值","伤愈估计"],Object.entries(r.branches).map(([k,v])=>cell(k==="daily"?"每日调整":"原布局",Math.round(v.completion_rate*100)+"%",v.mean_nights.toFixed(1),v.stops.food,(v.means_through_stop.retained||0).toFixed(1),(v.means_through_stop.assumed_recoveries||0).toFixed(1))).join(""))+'<p>三条模拟路径，仅作情景比较。未按真实伤愈、老化与补给校准。</p>');return}
 if(op==="plan"){
 let actions=r.action_preview?.actions||[];
 modal(kind,`<h3>${r.status==="offline_feasible"?(actions.length?"建议移动 "+actions.length+" 只":"保留原布局"):"未找到可行布局"}</h3><p>${esc(r.reason)}</p>${actions.map(a=>`<div class="line">${link(a.subject_id)}　${room(byId[a.subject_id]?.room_id)} → ${room(a.target_room)}</div>`).join("")}${(r.matches||[]).map(m=>`<p>${esc(m.allocated_profile)} · ${catName(m.parent_a)} × ${catName(m.parent_b)} · ${room(m.room_id)}</p>`).join("")}${r.mutation_rooms?`<p>目标配对使用 ${r.mutation_rooms.before} → ${r.mutation_rooms.after} 间房，仍由游戏自由择偶。</p>`:""}${approval(r)}`);return}
 let p=r.impact;
 modal(kind,`<h3>${r.selected==="original"?"保留原布局":"候选布局"}</h3><div class="line">收起 ${p.stores} 件 · 摆放 ${p.placements} 件 · 移动 ${p.cat_moves} 只猫</div>
 <p>储粮底线 ${p.food_floor} · 距离目标还差 ${p.capacity_gap}　吸引力底线 ${p.appeal_floor} · 还差 ${p.appeal_gap}</p><p>预计留屋 ${p.retained_before.mean.toFixed(2)} → ${p.retained_after.mean.toFixed(2)}</p>
 ${r.preview.store_first.map(x=>`<p>收起 #${esc(x)}</p>`).join("")}${r.preview.place_after_storage.map(x=>`<p>摆放 #${esc(x.instance_id)} → ${room(x.to)}　${esc(x.to_xy)}</p>`).join("")}<p>本次最多调整 ${r.max_changes} 件。每一步均需游戏读回，异常时停止。</p>
 ${table(["房间","舒适","刺激","健康","变异","吸引","储粮"],Object.entries(r.rooms||{}).map(([id,x])=>cell(room(id),...["Comfort","Stimulation","Health","Evolution","Appeal","FoodStorage"].map(k=>esc(r.before[id].base[k])+" → "+esc(x.base[k ])))).join(""))}${approval(r)}`)
 }catch(e){modal(kind,`<p class="alert">暂时无法提交此预览</p><p>${esc(e.message)}</p><small>请检查受管房容量、保护猫安置和育种目标，或稍后再试。</small>`)}
}
async function team(){
 const token=calculation;
 main(title(defense?"守家试选":"出征试选",defense?"优先显示已登记守家的成员。资格未知时请在游戏内核实，试选不改留用名单。":"手动试选，不会操作盒位或自动出发。",btn(defense?"切回出征":"守家试选","teamMode","","main"))+`<div class="toolbar">${Object.entries({require_all7:"全七",reject_injured:"无伤",reject_defects:"无缺陷",reject_disorders:"无病症"}).map(([k,v])=>check(k,v,prefs[k])).join("")}${btn("保存筛选","saveFilters")}${btn("清空试选","resetTeam")}</div><div class="loading" id="teamContent">核对整组离开后的配对…</div>`);
 for(const k in prefs)$(k).onchange=()=>{prefs[k]=flag(k);render().catch(e=>notice(e.message))};
 const r=await api("team",{defense,selected:picked,filters:{...prefs,reserved_parents:reserved}});if(token!==calculation)return;
 let entries=Object.entries(r.rows);
 if(defense)entries.sort(([,a],[,b])=>Number(b.marked)-Number(a.marked)||Number(b.native===true)-Number(a.native===true));
 let available=entries.filter(([id,row])=>!row.filters.length&&!row.restrictions.length);
 let other=entries.filter(([id,row])=>row.filters.length||row.restrictions.length);
 $("teamContent").className="split";
 $("teamContent").innerHTML=`<div><div class="strip between">${defense?"守家资格已核实 "+r.native_count+"　资格待核实 "+entries.filter(([,x])=>x.native==null).length:"原生合格 "+r.native_count}　符合当前筛选 ${available.length}　仅布局冲突 ${r.planned_only}</div>
 <div class="catlist">${available.map(([id,row])=>`<div class="stack">${card(byId[id],"pick",picked.includes(id))}${defense?`<small>${row.marked?"已登记守家 · ":""}${row.native===true?"守家资格已核实":"资格待核实"}</small>`:""}${row.conflict?tag(tr(row.conflict),"gold"):""}</div>`).join("")||empty("无符合条件的成员，试试调整筛选。")}</div>
 <details class="paper" style="margin-top:15px"><summary>查看未通过项 · ${other.length} 只</summary>${other.map(([id,row])=>`<div class="line">${link(id)}　${badges(row.restrictions,"alert")} ${badges(row.filters,"gold")}</div>`).join("")}</details></div>
 <div class="paper sticky"><div class="between"><h2>试选队伍</h2>${tag(picked.length+" / "+(defense?4:data.box.free??4),"gold")}</div><div class="stack">${picked.map(id=>card(byId[id],"pick",true)).join("")||empty(defense?"选择要比较的守家成员":"由你决定带谁出征")}</div>
 <div class="line"><b>独立配对　${r.before} → ${r.after}</b><p>受影响目标 ${r.impacts.length} · 任务中断 ${r.interrupted.length}</p></div>
 ${r.impacts.map(i=>`<p>${esc(i.profile)} · ${esc(i.target)}　${i.before.breeders.length} → ${i.after.breeders.length} 只</p>`).join("")}
 <div class="line"><h3>明确预约亲本</h3><small>与自动布局配对分开标注。</small>
 <select id="reserve" style="width:100%"><option value="">选择留在家中的亲本</option>${current().filter(c=>!reserved.includes(c.id)).map(c=>option(c.id,esc(c.name)+" #"+c.id)).join("")}</select>
 <div class="pillbar">${reserved.map(k=>btn(catName(k)+" ×","unreserve",k)).join("")}</div></div>
 <small>${defense?"按整组暂离估算供体影响，仅供比较。":"本次记录中的严格候选 "+r.prior_pool+" 只。未加载同会话候选群时该数为 0。"}</small></div>`;
 $("reserve").onchange=()=>{let id=field("reserve");if(id){reserved.push(id);picked=picked.filter(x=>x!==id);render().catch(e=>notice(e.message))}}
}
async function forecast(){
 const m=await getMorning();if(page!=="forecast")return;
 const f=m.overnight.food,h=data.config.husbandry||{},b=data.food_balance;
 const hasGoals=(data.config.policy?.profiles?.length||0)>0||Object.keys(data.library.profiles||{}).length>0;
 const balance=b?`<div class="paper" id="foodBalance"><div class="between"><h2>第 ${b.day-1} 天至第 ${b.day} 天 · 库存核对</h2>${tag("实测库存","good")}</div>
 <div class="toolbar"><strong>猫粮 ${b.before} → ${b.after}</strong> ${tag(b.net_decrease>=0?"净减少 "+b.net_decrease+" 份":"净增加 "+(-b.net_decrease)+" 份","gold")} <span>按每名住户一份估计 ${b.one_per_resident} 份</span>
 <strong>${b.residual===0?"与估计相同":b.residual<0?"比估计少 "+(-b.residual)+" 份":"比估计多 "+b.residual+" 份"}</strong></div>
 ${b.estimated==null?"":`<p>夜前免粮 ${Object.keys(b.exemptions).length} 只，修正后预计 ${b.estimated} 份，未解释净差 ${b.unexplained} 份。</p>`}
 <small>相邻两天观察到的库存差，可能包含补给和其他变动。没有据此改动消耗参数。</small></div>`:"";
 main(title("过夜模拟","比较不同补给节奏。所有模拟结果仅用于判断风险。")+
 `<div class="stack">${balance}<div class="paper"><h2>未来 30 夜 · 固定人口估算</h2>${f?`<p>当前 ${f.stock} 份，估计每夜 ${f.estimated_daily} 份，已核实修正 ${f.confirmed_adjustment}。</p>${table(["补给情景","覆盖","结果"],Object.entries(f.scenarios).map(([k,x])=>cell(({none:"无补给",expedition:"按出征周期",daily:"每日补给"})[k],x.nights+" 夜",x.completed?"完成":tag("粮食不足","alert"))).join(""))}`:'<p>粮食提醒已关闭。可在管理设置中填写储备和补给节奏。</p>'}</div>
 <div class="paper"><h2>种群变化</h2><p>模拟每日调整和原布局。需要已保存的育种目标和可用房间。</p>
 <fieldset><legend>情景参数</legend><div class="toolbar"><label>夜数<select id="days">${[14,30,60,100,300,1000].map(d=>option(d,d,14)).join("")}</select></label>${num("hazard","高龄每日死亡率 %",0,100)}${num("supply","每日补给",h.daily_supply||0)}${num("period","出征间隔",h.expedition_interval||0,1000)}${num("refill","每次补给",h.expedition_supply||0)}</div></fieldset>
 <div class="between"><small>每组 3 条路径 · 成熟 2 天 · 高龄 20 天 · 参数未校准</small>${hasGoals?"":btn("先保存育种目标","go","targets")}${btn("比较两个情景","runForecast","","main",!hasGoals)}</div></div></div>`)
}
function diagnostic(){
 const d={schema:1,build:/^[0-9]{1,12}$/.test(data.build)?data.build:"unknown",
   edition:data.edition==="user"?"user":"developer",online:!!data.online,
   count:{cats:data.cats.length,rooms:data.rooms.length,furniture:data.furniture.length,steps:data.journal.steps.length},
   tasks_ready:data.tasks.ready===true,record_ready:data.record.ready===true};
 return JSON.stringify(d,null,2);
}
function compareArchive(){
 const c=data.comparison;
 if(!c)return "";
 return `<div class="paper"><h2>档案核对 · 第 ${c.from_day} → ${c.to_day} 天</h2>
 <p>${c.shared} 只身份相同 · 新增 ${c.added.length} 只 · 缺席 ${c.absent.length} 只</p>
 ${c.campaign_matches?"":tag("存档连续性待核实","alert")}
 <p>编号复用 ${esc(c.reused.join("、")||"无")} · 保护名单缺席 ${esc(c.protected_missing.join("、")||"无")}</p>
 <h3>当前失去可繁殖供体的特征</h3>
 ${Object.entries(c.lost_carriers).map(([k,ids])=>`<p>${esc(k)} · 原持有者 #${esc(ids.join("、"))}</p>`).join("")||"未发现"}
 <p>仅比较可见技能、部位和全七基础属性。缺席或暂时无法繁殖不代表血线消失。</p></div>`
}
function historyPage(){
 main(title("变化与回执","缺席不会被记为死亡。保存请求返回后仍需退出读回和重新进屋核对。",btn("诊断预览","diagnostic")+btn("标记全部已读","read","","main",!Object.keys(data.unread).length))+
 `<div class="split"><div class="paper"><h2>第 ${data.day} 天 · ${data.today.length} 条</h2>${data.today.length?table(["成员","变化","位置"],data.today.map(x=>cell(link(x.id),tag(tr(x.kind),x.kind==="confirmed_dead"?"alert":"good"),room(byId[x.id]?.room_id))).join("")):empty("首次观察只建立基线")}</div>
 <div class="stack">${data.absent?.length?`<div class="paper"><h2>暂未见到的住户 · ${data.absent.length}</h2>
 <p>仅列上次仍存活的住户。离家、捐赠和其他去向需另行核对。</p>
 <div class="scroller" style="max-height:200px">${data.absent.map(c=>`<p>#${esc(c.id)}　${esc(c.name)} · 上次见于第 ${esc(c.day)} 天</p>`).join("")}</div></div>`:""}${compareArchive()}<div class="paper"><h2>操作核对</h2>${data.journal.steps.slice(-36).reverse().map(x=>`<div class="line"><small>第 ${x.day} 天 · ${tr(x.action.kind)} #${esc(x.action.subject_id)}</small><p>${tr(x.state)}</p></div>`).join("")||empty("没有配套日志")}</div>
 <div class="paper"><h2>任务保护</h2>${data.tasks.frontiers?.map(x=>`<div class="line"><b>${esc(x.profile_id)}</b><p>${esc(x.stage)} · ${esc(x.status)}</p></div>`).join("")||"暂无绑定任务"}<div class="pillbar">${data.tasks.protected_ids?.map(link).join("")||""}</div></div></div></div>`)
}
function settings(){
 const config=data.config,h=config.husbandry||{},npc=h.donations||{};
 main(title("管理设置","仅保存到本机手册。保存不执行管理动作，不更改游戏内开关。",btn("保存并复核","saveSettings","","main"))+
 `<div class="stack"><div class="grid"><div class="paper"><h2>人口控制</h2>${check("enabled","按目标预览",h.enabled)}<fieldset><div class="stack">
 ${num("target","目标上限",h.target??current().length)}${num("minimum","最低保留",h.minimum)}${num("limit","单日减员上限",config.max_daily_disposals,512)}${num("adoptions","单日接收上限",config.max_daily_adoptions,512)}</div></fieldset>
 ${check("special","保留特殊繁殖类型",config.policy.selection?.simplify_breeding_types===false)}</div>
 <div class="paper"><h2>粮食管理</h2><select id="food">${[["off","关闭"],["warn","仅提醒"],["pause","低储备暂停非必要接收"]].map(([k,v])=>option(k,v,h.food_mode)).join("")}</select>
 <fieldset><div class="stack">${num("food_reserve","最低储备",h.food_reserve)}${num("daily_supply","每日补给",h.daily_supply)}${num("expedition_interval","出征间隔",h.expedition_interval)}${num("expedition_supply","每次补给",h.expedition_supply)}</div></fieldset><small>粮食偏低不会自动减员。</small></div>
 <div class="paper"><h2>保护储备</h2><div class="stack">${num("healthy_all7","健康全七",h.healthy_all7)}${num("pairs","可繁殖配对",h.pairs)}${num("young","年轻替代",h.young)}${num("young_max_age","年轻年龄上限",h.young_max_age??7)}${num("expedition","出征后备",h.expedition)}</div></div></div>
 <div class="paper"><h2>淘汰前考虑 NPC 捐赠</h2><div class="row">${check("donate","开启暂留",npc.enabled)}${["Tink","Frank","Organ Grinder"].map((k,i)=>check("npc"+i,k,npc.selected?.includes(k))).join("")}</div><small>未选时不新增暂留。资格未知不自动清理或丢弃。</small></div>
 <div class="paper"><h2>房间托管</h2>${table(["房间","用途","允许安置保护猫","繁育","容量","配对上限"],config.planner.rooms.map((r,i)=>cell(room(r.id),`<select id="role${i}">${["manual","safe","storage","breeding","genetics","outcross","mutation","fight","mutation_fight"].map(k=>option(k,tr(k),r.role)).join("")}</select>`,check("safe"+i,"允许",r.safe),check("breed"+i,"启用",r.breeding),num("capacity"+i,"",r.capacity),num("pair"+i,"",r.pair_capacity))).join(""))}</div>
 <div class="between"><span>自动减员和代捐均未开放。</span>${btn("保存并复核","saveSettings","","main")}</div></div>`)
}
async function saveSettings(){
 const h={enabled:flag("enabled"),food_mode:field("food"),donations:{enabled:flag("donate"),selected:["Tink","Frank","Organ Grinder"].filter((k,i)=>flag("npc"+i))}};
 for(let k of ["target","minimum","food_reserve","daily_supply","expedition_interval","expedition_supply","healthy_all7","pairs","young","young_max_age","expedition"])h[k]=number(k);
 const rooms=data.config.planner.rooms.map((r,i)=>({...r,role:field("role"+i),safe:flag("safe"+i),breeding:flag("breed"+i),capacity:number("capacity"+i),pair_capacity:number("pair"+i)}));
 if(rooms.some(r=>r.role==="manual"&&(r.safe||r.breeding)||r.role!=="manual"&&!r.capacity||r.pair_capacity*2>r.capacity))throw Error("手动房请关闭安置和繁育。配对上限不能超过房间容量的一半。");
 apply(await api("settings",{husbandry:h,limit:number("limit"),adoptions:number("adoptions"),special:flag("special"),rooms}));
 notice("设置已保存，本次没有游戏写入");await navigate("care")
}

const promptText={saveStar:"确认保存收藏和移动锁？",removeStar:"确认取消收藏？独立留用和任务保护仍然有效。",hold:"确认登记留用？",resume:"解除该猫的留用？此操作不丢弃猫。",end:"确认本次守家结束？全部成员将按登记方式结算。"};
let batchBusy=false,defense=false;
async function runBatch(params){
 if(batchBusy)throw Error("上一批仍在核对，请勿重复提交");
 batchBusy=true;
 const dlg=$("popup"),begin=performance.now(),writing=params.mode==="confirm";
 const block=e=>e.preventDefault();
 dlg.addEventListener("cancel",block);
 let timer;
 try{
  dlg.innerHTML=`<h2>${writing?"正在逐只核对 "+params.actions.length+" 只猫":params.mode==="cancel"?"正在取消本批":"正在核对本批名单"}</h2>
   <div role="status" class="loading">${writing?"进度见游戏内提示。请留在猫舍，暂勿移动猫或退出游戏。":"读取当前存档、任务和保护设置。本步不会移除猫。"}</div>
   <p>已等待 <span id="batchSeconds">0</span> 秒 · ${writing?"期间可能短暂停顿，请勿重复提交。":"请稍候。"}</p>`;
  dlg.showModal();
  const clock=$("batchSeconds");
  timer=setInterval(()=>clock.textContent=Math.floor((performance.now()-begin)/1000),250);
  return await api("batch",params);
 }catch(error){
  if(!writing)throw error;
  throw Error("执行结果待核对，请先刷新并查看变化与回执，不要重发。"+error.message);
 }finally{
  clearInterval(timer);
  dlg.removeEventListener("cancel",block);
  dlg.close();batchBusy=false;
 }
}
async function action(op,v){
 switch(op){
 case "go":return navigate(v);
 case "close":return $("popup").close();
 case "cat":return cat(v);
 case "room":await getMorning();return roomSheet(v);
 case "filter":filter=v;query="";return navigate("roster");
 case "choose":toggle(compare,v,4);$("popup").close();return navigate("roster");
 case "compare":return modal("并排比较",`<div class="grid">${compare.map(k=>sheet(byId[k])).join("")}</div>`);
 case "diagnostic":{
   const levels={off:"关闭",read:"只读",execute:"可执行"};
   return modal("诊断与版本能力",`<p>仅导出下方摘要。不会联网发送。</p><pre>${esc(diagnostic())}</pre>
   ${btn("保存诊断摘要","downloadDiagnostic")}<h3>本版能力上限 · 实际执行还需核对部署与场景</h3>
   ${Object.entries(data.capabilities).map(([k,f])=>`<div class="line"><b>${esc(k)}</b><p>${esc(levels[f.level])} · ${esc(f.save)} · ${esc(f.scene)}</p></div>`).join("")}`);
 }
 case "downloadDiagnostic":{
   const a=document.createElement("a");
   a.href=URL.createObjectURL(new Blob([diagnostic()],{type:"application/json"}));
   a.download="AutoHouse-summary.json";a.click();setTimeout(()=>URL.revokeObjectURL(a.href),1000);return;
 }
 case "read":apply(await api("ack",{ids:Object.keys(data.unread)}));return render();
 case "import":{
   const c=byId[v]; $("popup").close();source="cat";kw=c.name;category=side=status="";offset=0;
   const r=await api("browse",{view:{source:"cat",query:v}});
   const entry=r.items.find(i=>i.holders.includes(v));
   if(!entry)throw Error("未找到可导入成员");
   selected=[...new Set(selected.concat(entry.members.filter(k=>r.details[k].inheritable)))];return navigate("targets")
 }
 case "source":back.push({source,kw,category,side,status,offset});source=v;offset=0;return targets();
 case "back":({source,kw,category,side,status,offset}=back.pop());return targets();
 case "clear":kw=category=side=status="";offset=0;return targets();
 case "next":case "prev":offset=Math.max(0,offset+(op==="next"?100:-100));window.scrollTo(0,0);return search();
 case "trait":toggle(selected,v);groupRefs=groupRefs.filter(g=>data.library.groups[g].every(k=>selected.includes(k)));basket();return search();
 case "add":{
   const item=last.items[Number(v)];
   selected=[...new Set(selected.concat(item.members.filter(k=>last.details[k].inheritable)))];
   if(item.source==="groups"&&!groupRefs.includes(item.name))groupRefs.push(item.name);
   if(item.source==="saved"){scheme=item.name;$("scheme").value=scheme}
   basket();return search()
 }
 case "reset":selected=[];scheme="";groupRefs=[];$("scheme").value="";basket();return search();
 case "checkGoal":return goal();
 case "saveProfile":case "saveGroup":case "delGroup":{
   const name=op==="delGroup"?v:scheme.trim();if(!name)throw Error("请填写名称");
   let change={name,op:op==="saveProfile"?"profile":op==="saveGroup"?"group":"delete",members:selected,groups:groupRefs};
   const affected=Object.entries(data.library.profiles).filter(([id,x])=>x.groups[name]).map(([id])=>id);
   if(op==="saveProfile"){
      if(data.library.profiles[name]&&!confirm("更新同名方案？旧预测将失效，绑定任务保留原保护。"))return;
      change.members=selected.filter(k=>!groupRefs.some(g=>data.library.groups[g].includes(k)))
   }else if(op==="saveGroup"&&data.library.groups[name]){
      if(!confirm("覆盖共享组 "+name+"？引用它的方案有 "+(affected.join("、")||"无")+"。"))return;
      change.sync=affected.filter(k=>confirm("是否同步到方案「"+k+"」？取消将保留该方案的旧成员。"))
   }else if(op==="delGroup"&&!confirm("删除「"+name+"」？保留已保存方案的成员。"))return;
   apply(await api("edit",{change}));groupRefs=[];notice(data.library.pending_migrations?.[name]?"已保留原任务，等待迁移核对":"已保存到当前存档的手册");return targets()
 }
 case "qaReview":{
 const target=data.config.husbandry.target,save=data.save;
 if(!confirm("仅测试副本 "+save+"，确认目标 "+target+" 只并读取受保护名单？本步不会移除。"))return;
 const r=await runBatch({mode:"review",target,save,choices:{exclude:excluded,send,skip_donation:skip}});
 const x=r.population_preview;
 const list=r.actions.map(a=>catName(a.subject_id)+" #"+a.subject_id+" · "+room(a.source_room)).join("\n");
 if(!r.actions.length){notice("没有获准的动作。"+tr(x.shortfall_reason||x.reason));return}
 const agreed=confirm("测试副本 "+save+" · "+x.before+" → "+x.after+" 只。\n"+list+"\n确认只移除上述成员？取消后不补位。执行中可能短暂停顿，请保持在猫舍。");
 if(!agreed){await runBatch({mode:"cancel"});notice("本批已取消");return}
 const ack=await runBatch({mode:"confirm",save,target,actions:r.actions,preview_id:r.request_id});
 notice("已核对 "+ack.results.length+" 步，仍需退出读回");return start("refresh")
 }
 case "skip":skip=!skip;send={};morning=null;return render();
 case "exclude":toggle(excluded,v);morning=null;return render();
 case "teamMode":defense=!defense;picked=[];return render();
 case "pick":toggle(picked,v,defense?4:data.box.free??4);return render();
 case "unreserve":toggle(reserved,v);return render();
 case "saveFilters":await api("preferences",{filters:prefs});data.team_filters={...prefs};notice("已保存到当前存档的手册");return;
 case "resetTeam":picked=[];return render();
 case "saveSettings":return saveSettings();
 case "auto":{
   const modes=[...flag("autoClean")?["clean"]:[],...flag("autoPlan")?["plan"]:[]];
   if(modes.length&&!confirm("从下一游戏日起自动执行所选托管任务？关闭助手后停止。"))return;
   apply(await api("auto",{modes}));return render()
 }
 case "lockPiece":apply(await api("lockPiece",{id:v}));return render();
 case "clean":{
   const r=await api("clean");
   return modal("清理受管房间",r.actions.map(a=>a.kind==="CleanPoop"?"<p>清粪 #"+esc(a.subject_id)+"</p>":"<p>清理遗体 "+catName(a.subject_id)+"</p>").join("")+(!r.actions.length?"没有可清理的项目。":"")+approval(r))
 }
 case "special":{
   const r=await api("special",{index:v}),a=r.action;
   return modal(esc(r.title),`<p>#${esc(a.subject_id)} · ${a.kind==="StoreFurniture"?"收回":"放入"} · ${room(a.room_id)} · ${esc(a.xy)}</p><p>${esc(r.note)}</p>${approval(r)}`)
 }
 case "execute":{
   if(!confirm("确认这份清单？已完成的步骤无法通过关闭窗口撤销。"))return;
   batchBusy=true;
   modal("正在执行","正在逐步核对，请保持猫舍界面，勿切档或再次提交。");
   try{const r=await api("execute",{ticket:v,confirmed:true});$("popup").close();await start("refresh");notice("已读回 "+r.completed+" 步")}
   finally{batchBusy=false}
   return
 }
 case "plan":case "furniture":return compute(op);
 case "runForecast":return compute("forecast");
 default:
 if(promptText[op]){
   const c=byId[v],batch=c.holds?.batch;
   const names=op==="end"?data.cats.filter(x=>x.holds?.batch===batch).map(x=>x.name).join("、"):c.name;
   if(!confirm(names+"\n"+promptText[op]))return;
   const q={id:v,native:c.native_id64,confirm:true,operation:({saveStar:"save",removeStar:"remove",hold:"retain",resume:"resume",end:"end_defense"})[op]};
   if(op==="saveStar")Object.assign(q,{note:field("note"),move_lock:flag("lockCat")});
   if(op==="hold")Object.assign(q,{defend:flag("defend"),breeding:flag("holdBreed"),after:"decide"});
   apply(await api("collection",q));$("popup").close();notice("已收到回执并核对新台账");return render()
 }
 }
}
document.addEventListener("click",async e=>{
 if(batchBusy)return;
 const b=e.target.closest("button[data-do]");if(!b||b.disabled)return;b.disabled=true;
 try{await action(b.dataset.do,b.dataset.val)}catch(err){
  if(b.dataset.do==="qaReview")modal("本批待核对",esc(err.message));
  else{notice(err.message);if($("popup").open)modal("操作未完成",esc(err.message))}
 }finally{b.disabled=false}
});
document.addEventListener("change",async e=>{
 if(!e.target.matches(".recipient"))return;
 const id=e.target.dataset.id;if(e.target.value)send[id]=e.target.value;else delete send[id];
 skip=false;morning=null;try{await render()}catch(err){notice(err.message)}
});
async function start(mode){
 $("reload").disabled=true;
 try{apply(await api(mode));await render()}catch(e){main(empty(esc(e.message)));notice(e.message)}finally{$("reload").disabled=false}
}
$("reload").onclick=()=>start("refresh");
if(pages.some(p=>p[0]===location.hash.split("/")[1]))page=location.hash.split("/")[1];
start("open");

async function evolution(){
 const serial=calculation;
 main(title("变异探索","按两次完整观察比较变异，未知资格不视作可用。")+'<div class="loading">核对观察与供体…</div>');
 const r=await api("evolution");if(serial!==calculation)return;
 Object.assign(words,{care:"优先照护",safeguard:"转移保种",rotate:"退出探索",vacate:"先腾位置",explore:"进入探索",breed_backup:"保种备份",no_safe_vacancy:"缺安全位置",locked_or_pending:"锁定或待处理",move_budget:"额度不足",needs_care:"伤猫或幼猫",manual_lock_or_task:"手动保护或任务",asymmetric:"左右不同",discovery_hold:"发现暂留",no_open_part:"无空位",food_or_population:"粮食或人口限制",withdrawals_pending:"先安排退出",unsafe_exploration:"风险房",valuable_or_last:"关键性状",collection_or_retention:"收藏留用",no_exit_reserve:"缺撤出预留",fight_not_approved:"未批准打架",not_living_resident:"非在舍活猫",no_suitable_room_or_slot:"缺房间或部位",trip_or_npc:"出征或捐赠",target_closed:"目标不可用",library_unreviewed:"保护库未核对",observation_unavailable:"观察不完整",time_limit:"停留到期",evacuate:"待转出",caregiver:"待照护",maintain:"继续保种",review_release:"可复核",missing:"缺席",lost:"死亡",away:"外出"});
 main(title("变异探索","仅比较已观测到的变化，不推断具体变异概率。暂留与建议只在本机工作区展示。")+
 `<div class="stack"><div class="paper"><h2>本日发现 · ${r.recent.length}</h2>
 ${r.recent.map(x=>`<div class="line">${link(x.id)}　${room(x.from)}　${x.held_parts.map(description).join("、")}　${tag(tr(r.lineages[x.id]?.status),"gold")}</div>`).join("")||"<small>没有可确认的新变化。首次打开可传入前一天的完整快照。</small>"}
 ${Object.entries(r.lineages).map(([id,x])=>`<div class="line">${link(id)}　${tr(x.status)}　${Object.entries(x.traits||{}).map(([k,t])=>`<p>${description(k)} · 其他供体 ${t.other_donors.length} 只 · 稳定携带 ${t.stable.length} 只 · ${t.mate?catName(t.mate):"缺低亲缘配偶"}</p>`).join("")}</div>`).join("")}</div>
 <div class="paper"><h2>转房建议 · ${r.moves.length}</h2>${r.moves.map(x=>`<p>${link(x.id)}　${room(x.from)} → ${room(x.to)} · ${tr(x.reason)}</p>`).join("")}
 ${Object.entries(r.blocked).map(([id,x])=>`<p>${link(id)}　${tr(x)}</p>`).join("")||"<small>无待解决的转房冲突</small>"}</div>
 <div class="paper"><h2>逐猫机会</h2>${table(["成员","房间","可尝试部位","停留夜数","限制"],Object.entries(r.rows).map(([id,x])=>cell(link(id),room(x.room),x.open.map(tr).join("、")||"—",x.nights,badges(x.reasons))).join(""))}</div></div>`)
}
