import json
import sys
import tempfile
import unittest
from pathlib import Path
from copy import deepcopy
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from house import targets, daily, storage
from House import report


def fixture():
    cats=[]
    for i in range(3):
        cats.append(dict(id=str(i),native_id64="native"+str(i),alive=True,stray=False,name="cat"+str(i),
                         room_id="R",location_kind="room",base_stats=[7]*7,injured=False,retired=False,expedition_eligible=True,
                         is_kitten=False,breeding_eligible=True,disorder_slots=[],birth_defects=[],
                         native_pair_kinship={str(k):.01 for k in range(3)},
                         physical_parts=[dict(slot="arm_left",part_id=1),dict(slot="arm_right",part_id=2)]))
    return dict(save_id="whatever01.sav",complete=True,day=3,source=dict(session_id="s"),cats=cats,rooms=[dict(id="R")])


def inventory():
    rows={}
    for i in range(3):
        rows[str(i)]=dict(available=i!=2,managed=True,display_active=["Flash2"] if i==1 else ["Sparks"],
                          display_passive=["Barbed"] if i==1 else [])
    return dict(members=rows,stock=dict(simultaneous_pairs=2,routes={}),after=dict(simultaneous_pairs=0,routes={}))


class Targets(unittest.TestCase):
    def test_local_navigation(self):
        cat=dict(categories=dict(abilities={"Flash":dict(id="Flash",name={"zh-cn":"闪光"},description={"zh-cn":"照亮全屋"})},
                  mutations={"head:9":dict(id="head:9")}))
        b=targets.Browser(fixture(),cat,inventory(),{"groups":{"培养":["active/Flash","passive/Barbed"]}})
        for q in ("闪光","照亮","fLaSH2","培养"):
            self.assertGreater(b.browse(source="global",query=q)["total"],0)
        self.assertEqual(b.browse(source="groups",query="闪光")["total"],1)
        self.assertEqual(b.browse(source="catalog",side="arm_right")["total"],1)
        chosen=b.browse()["items"][0]["members"]
        r=b.interact([dict(add=chosen),dict(view={"source":"catalog","query":"head:9"}),
                      dict(add=["part/head:9","active/Flash","active/Sparks","passive/Barbed"]),
                      dict(back=True),dict(clear=True)])
        self.assertIn("part/head:9",r["selected"])
        self.assertEqual(r["details"]["part/head:9"]["reason"],"not_owned")
        self.assertEqual(r["planning_runs"],0)
        self.assertEqual(r["view"]["source"],"house")
        self.assertEqual(b.browse(query="no_match")["total"],0)
        self.assertEqual(b.browse(source="catalog",query="Sparks")["donors"],1)
        self.assertEqual(len(b.combos),2)

    def test_group_copy_and_migration(self):
        def change(data,**op):
            return targets.edit_library(data,op)["library"]
        lib=change({},op="group",name="g",members=["active/Flash2","active/Flash","passive/Barbed"])
        for n in ("p","q"):
            lib=change(lib,op="profile",name=n,groups=["g"],members=["part/arms:1","part/arms:2","part/head:9"])
        saved=json.loads(json.dumps(lib))
        p=saved["profiles"]["p"]["profile"]
        self.assertEqual(p["skills"],["Flash"])
        self.assertEqual(p["allowed"]["arms"],["arms:1","arms:2"])
        lib=change(saved,op="group",name="g",members=["active/Sparks"],sync=["p"])
        self.assertEqual(lib["profiles"]["q"]["profile"],p|{"id":"q"})
        lib["tasks"]=[dict(id="a",profile_id="p",participants=["1"],intermediate_ids=["2"])]
        lib=change(lib,op="profile",name="p",members=["passive/X"])
        self.assertIn("p",lib["pending_migrations"])
        self.assertEqual(lib["profiles"]["p"]["profile"]["skills"],["Sparks"])
        self.assertEqual(change(lib,op="delete",name="g")["profiles"]["q"]["profile"],p|{"id":"q"})
        with self.assertRaises(ValueError):
            targets.compile_profile("bad",["passive/SkillShare"])

    def test_bottlenecks(self):
        data=inventory()
        data["night"]=dict(rooms={"R":dict(breeding_enabled=True,allowed_for_protected=True,risks=[],care_places=0)})
        data["pairs"]=[["0","1"]]
        row=dict(breeders=["0"],paired=["0"],young=[],holders=["0"])
        other=dict(breeders=["1"],paired=["1"],young=["1"],holders=["1"])
        route={"active:Sparks":row,"passive:Barbed":other,"complete":dict(holders=[])}
        data["stock"]["routes"]["p"]=route
        run=lambda:targets.bottlenecks(dict(id="p"),data,fixture()["cats"])
        self.assertTrue(run()["scattered"])
        self.assertEqual(run()["targets"][0]["reasons"],["unique","no_young_replacement"])
        route["complete"]["holders"]=["2"]
        self.assertFalse(run()["scattered"])
        row.update(breeders=["0","1"],young=["1"])
        self.assertEqual(run()["targets"][0]["next"],"combine")
        data["night"]["rooms"]["R"]["risks"]=["fight"]
        self.assertEqual(run()["targets"][0]["next"],"review_rooms")
        row["paired"]=[]
        self.assertEqual(run()["targets"][0]["next"],"check_compatibility")
        row["breeders"]=[]
        self.assertEqual(run()["targets"][0]["next"],"seek_visitor")


class Daily(unittest.TestCase):
    def test_today(self):
        s=fixture()
        first=daily.roster(s)
        self.assertFalse(first["unread"])
        s["cats"][0]["injured"]=True
        s["cats"][1]["retired"]=True
        s["cats"].pop()
        state=daily.roster(s,first["state"])
        self.assertEqual(state["absent"],["2"])
        self.assertEqual(len(state["unread"]),2)
        same=daily.roster(s,state["state"],ack=state["unread"])
        self.assertFalse(same["unread"])
        s["cats"][0]["injured"]=False
        now=daily.roster(s,same["state"],query=dict(filters={"event":"healed"},compare=["0","1"]))
        self.assertEqual(now["total"],1)
        self.assertEqual(now["planning_runs"],0)
        self.assertNotIn("returned",now["rows"][0]["today"])
        s["cats"][0]["native_id64"]="reused"
        with self.assertRaises(ValueError):
            daily.roster(s,now["state"])

    def test_net_food_is_not_calibration(self):
        before=fixture()|dict(food=500)
        before["cats"]=[before["cats"][0]|dict(id=str(i),native_id64="id"+str(i)) for i in range(137)]
        state=daily.roster(before)["state"]
        now=before|dict(day=4,food=369)
        current=daily.roster(now,state)
        self.assertEqual(current["food_balance"],dict(day=4,before=500,after=369,net_decrease=131,
                         one_per_resident=137,residual=-6,calibrated=False))
        self.assertEqual(daily.roster(now|dict(food=450),current["state"])["food_balance"],current["food_balance"])
        self.assertIsNone(daily.roster(now|dict(day=5),state)["food_balance"])
        self.assertIsNone(daily.roster(now)["food_balance"])
        self.assertEqual(daily.roster(now|dict(food=505),state)["food_balance"]["net_decrease"],-5)

    def test_verified_diets_before_deaths(self):
        s=fixture()|dict(food=500,game_build_id='27561992')
        def mouth(v):
            return dict(slot='mouth',native_definition_type=3,native_index_enabled=True,part_id=v,lookup_part_id=v)
        s['cats'][0].update(physical_parts=[mouth(4294967294)],disorder_slots=['Vegan'])
        s['cats'][1]['physical_parts']=[mouth(329)]
        s['cats'][2]['physical_parts']=[mouth(328)]
        before=daily.roster(s)['state']
        s.update(day=4,food=499)
        s['cats'][0]['alive']=False
        s['cats'][2]['alive']=False
        result=daily.roster(s,before)
        self.assertEqual(result['food_balance']['exemptions'],{'0':'Vegan','1':'mouth:329'})
        self.assertEqual(result['food_balance']['estimated'],1)
        self.assertEqual(result['food_balance']['unexplained'],0)
        self.assertEqual(result['state']['food_exemptions'],{'1':'mouth:329'})

    def test_actual_morning_uses_previous_birth_date(self):
        s=fixture()
        baseline=daily.roster(s)["state"]
        s["day"]+=1
        for i in range(3,6):
            s["cats"].append(s["cats"][0] | dict(id=str(i), native_id64="native"+str(i),
                stray=i==5,is_kitten=True,lifecycle={"age_days":1,"birth_day":3},
                parents={"parent_a":"1","parent_b":"2"} if i!=4 else {}))
        next_day=daily.roster(s,baseline)
        self.assertEqual([v["kind"] for v in next_day["today"]],["born","discovered","discovered"])
        self.assertEqual(daily.roster(s,next_day["state"])["today"],next_day["today"])
        self.assertFalse(any(e["kind"]=="born" for e in daily.roster(s)["today"]))

    def test_injury_change_with_equal_total(self):
        s=fixture()
        c=s["cats"][0]
        c.update(injured=True,injury_counts=[1,0]+[0]*14)
        first=daily.roster(s)
        c["injury_counts"][:2]=[0,1]
        second=daily.roster(s,first["state"])
        kinds={e["kind"] for e in second["today"]}
        self.assertEqual(kinds,{"injury_reduced","injury_increased"})
        self.assertEqual(first["state"]["members"][c["id"]]["injury_counts"][0],1)

    def test_retirement_not_a_defense_permission(self):
        s=fixture()
        c=s["cats"][0]
        c.update(retired=True,expedition_eligible=False,breeding_eligible=True)
        for evidence,kind,defense in [({},"unknown",None),
                ({"retirement_kind":"ordinary","defense_eligible":True},"ordinary",True),
                ({"retirement_kind":"super","defense_eligible":False},"super",False)]:
            row=daily.roster(s,evidence={c["native_id64"]:evidence})["state"]["members"][c["id"]]
            self.assertEqual(row["retirement_kind"],kind)
            self.assertIs(row["defense_eligible"],defense)
            self.assertFalse(row["expedition_eligible"])
            self.assertTrue(row["breeding_eligible"])

    def test_defense_trial_is_not_a_box_transfer(self):
        s=fixture()
        c=s["cats"][0]
        c.update(retired=True,expedition_eligible=False)
        s["collection"]={"holds":{"0":{"batch":"defense"}}}
        r=daily.team(s,inventory(),["0"],{},defense=True)
        self.assertTrue(r["rows"]["0"]["marked"])
        self.assertIsNone(r["rows"]["0"]["native"])
        self.assertFalse(r["game_writes"] or r["execution"])
        self.assertIn("retired",daily.team(s,inventory(),[],{})["rows"]["0"]["restrictions"])
        c["defense_eligible"]=False
        with self.assertRaises(ValueError):
            daily.team(s,inventory(),["0"],{},defense=True)

    def test_team_trip(self):
        s=fixture()
        inv=inventory()
        status={"preview":{"excluded":{"0":["planned_parent"]},"planned_parents":["0"]}}
        outcome=daily.team(s,inv,["0","1"],{},status,[dict(id="t",participants=["0"])])
        self.assertTrue(outcome["rows"]["0"]["trial_only"])
        self.assertEqual((outcome["before"],outcome["after"],outcome["interrupted"]),(2,0,["t"]))
        self.assertFalse(outcome["execution"])
        trip=dict(save_id=s["save_id"],day=3,already_boxed=["0"],cancelled=True,interrupted=True,
                  members={c["id"]:dict(origin="R",native_id64=c["native_id64"],moved=True) for c in s["cats"]})
        s["cats"][0]["in_adventure_box"]=s["cats"][1]["in_adventure_box"]=True
        a=daily.reconcile_trip(s,trip)
        self.assertEqual([x["id"] for x in a["return_preview"]],["1"])
        self.assertTrue(a["pause_conflicts"])
        self.assertEqual(a["trip"]["members"]["2"]["phase"],"cancelled_or_unverified")
        s["cats"][1]["in_adventure_box"]=False
        b=daily.reconcile_trip(s,trip|{"kind":"butch_job"},{"native1":{"departed":True}})
        self.assertEqual(b["trip"]["members"]["1"]["phase"],"job_return")
        s["cats"][1]["injured"]=True
        c=daily.reconcile_trip(s,b["trip"])
        self.assertFalse(c["trip"]["members"]["1"]["first_room"]["injured"])
        self.assertTrue(c["trip"]["members"]["1"]["current"]["injured"])

    def test_verified_manual_recipient(self):
        s=fixture()
        s["npc_observations"]={"Tink":dict(progress=8,cats={"0":dict(native_id64="native0",eligible=True)})}
        new=deepcopy(s)
        new["cats"].pop(0)
        readback=lambda:storage.donation_followup(s,new,{"0":"Tink"},{})["findings"]["0"]
        self.assertEqual(readback(),"missing_unconfirmed")
        new["npc_observations"]["Tink"]["progress"]=9
        self.assertEqual(readback(),"confirmed_manual")
        new["cats"].pop(0)
        self.assertEqual(readback(),"missing_unconfirmed")
        outside=deepcopy(s)
        outside["cats"][0].update(location_kind="outside_or_unassigned",room_id=None)
        self.assertEqual(storage.donation_followup(s,outside,{"0":"Tink"},{})["findings"]["0"],"recheck_outside")

    def test_history(self):
        actions=[dict(id=str(i)) for i in range(3)]
        run=dict(day=3,status="failed",request=dict(actions=actions),
                 result=dict(called_index=1,results=[dict(action=actions[0],verified=True,success=True)],
                             persistence=dict(status="native_guarded_request_returned")))
        log=daily.reconcile_operations(dict(cleanup=dict(runs=[run])))
        self.assertEqual([r["state"] for r in log["steps"]],["save_requested","called_pending","not_called"])
        self.assertFalse(log["retry"])

    def test_restore_and_donation(self):
        s=fixture()
        state=storage.initial(s,"campaign")
        state["protected"]={"0":"native0"}
        state["old_request"]=1
        restored=s|dict(day=2)
        diff=storage.check(restored,state,"campaign")
        draft=storage.rebind(restored,state,"campaign",diff)
        self.assertNotIn("old_request",draft)
        self.assertTrue(draft["planned"])
        with self.assertRaises(ValueError):
            storage.check(s,state,"other")
        with self.assertRaises(ValueError):
            storage.check(s|dict(save_id="steamcampaign01.sav"),state,"campaign")
        new=deepcopy(s)
        new["cats"][0]["native_id64"]="new0"
        self.assertTrue(storage.check(new,state,"campaign")["review_required"])
        with tempfile.TemporaryDirectory() as folder:
            d=Path(folder)
            storage.publish(d/"s",s)
            storage.publish(d/"state",state)
            storage.paired_backup(d/"s",d/"state",d/"backup","campaign")
            self.assertEqual(storage.read(d/"backup/ledger.json"),state)
            self.assertEqual(len(storage.read(d/"backup/index.json")["sha256"]["ledger.json"]),64)
        record=state|dict(identity="campaign",collection=[],movement_locks=[],removed={"0":"native0"})
        del record["campaign"]
        self.assertIn("removed_reappeared",storage.check(s,record,"campaign")["warnings"])
        record.update(removed={},tasks=[dict(id="0",native_id64="native0")])
        self.assertIn("task_settings_missing",storage.check(s,record,"campaign")["warnings"])
        new["cats"].pop(0)
        f=storage.donation_followup(s,new,{"0":"Tink"},{})
        self.assertEqual(f["findings"]["0"],"missing_unconfirmed")
        self.assertFalse(f["old_batch_valid"])
        self.assertEqual(f["quota_used"],0)

    def test_no_planner(self):
        self.assertEqual(report(fixture(),{},None,{},None)["planning_runs"],0)


if __name__=="__main__":
    unittest.main()
