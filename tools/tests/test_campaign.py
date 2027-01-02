"""Synthetic laboratory integration checks. No real game file or save required."""
import argparse
import copy
import json
from pathlib import Path
import sys
import unittest

sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from house.campaign import Campaign, validate, stray, house_type
from house.lab import Engine, ROOT, cat, room, mutate, newborns, remove

EXE = ROOT/'build/evolution/Release/AutoHouseLab.exe'


class CampaignChecks(unittest.TestCase):
    def setUp(self):
        self.cfg=json.loads((ROOT/'config/campaign-example.json').read_text(encoding='utf8'))
        validate(self.cfg)
        self.engine=Engine(EXE)
        self.addCleanup(self.engine.__exit__,None,None,None)

    def test_first_night_and_determinism(self):
        c=Campaign(self.engine,self.cfg,'manual',891)
        r=c.run(1,True)
        self.assertEqual(r['windows']['1']['living'],3)
        self.assertEqual(c.food,18)
        self.assertEqual(len([x for x in c.cats.values() if x['age']==1]),1)
        self.assertEqual(sum(x['retired'] for x in c.cats.values()),2)
        self.assertFalse(r['first'])
        self.assertEqual(r,Campaign(self.engine,self.cfg,'manual',891).run(1,True))

    def test_one_room_negative_control(self):
        self.cfg['player']['priority']=[]
        paths=[Campaign(self.engine,self.cfg,arm,231).run(30,True) for arm in ('manual','rooms')]
        self.assertEqual(paths[0],paths[1])
        self.assertNotIn('attic',paths[0]['first'])

    def test_dual_pre_hit_and_squad(self):
        a=Campaign(self.engine,self.cfg,'D',9)
        b=Campaign(self.engine,self.cfg,'P4',9)
        self.assertEqual(a.run(14,True),b.run(14,True))
        pool={f'sim/{i}':cat('Main',0,[7]*7,age=i+1) for i in range(6)}
        pool['sim/0']['retired']=True
        pool['sim/1']['disorder']=True
        self.assertEqual(self.engine.seven_reserve(pool,True,True),{f'sim/{i}' for i in range(2,6)})

    def test_dual_caps_only_extra_outsiders(self):
        m=Campaign(self.engine,self.cfg,'P4',11)
        m.day,m.food,m.events=90,100,[]
        m.goals['all7_born']=80
        m.player['adherence']=1.
        limit=m.player['population']+4
        m.cats={f'sim/{i}':cat('Main',i%2,[7]*7) for i in range(limit)}
        self.assertTrue(m.dual_room_plan())
        m.lineage_headroom=4
        self.assertFalse(m.dual_room_plan())
        m.receive()
        self.assertEqual(len(m.cats),limit)
        m.receive(1)
        self.assertEqual(len(m.cats),limit+1)
        del m.cats['sim/0'],m.cats['sim/1']
        self.assertTrue(m.dual_room_plan())
        m.receive()
        self.assertEqual(len(m.cats),limit)

    def test_separate_adults_from_kitten_reserves(self):
        base=Campaign(self.engine,self.cfg,'P6',28)
        m=Campaign(self.engine,self.cfg,'P7',28)
        self.assertEqual(base.run(14,True),m.run(14,True))
        m.cats={f'sim/{i}':cat('Main',i%2,[7]*7,age=1 if i<4 else 3) for i in range(8)}
        m.day=40
        m.goals={'all7_born':30}
        self.assertFalse(m.reserve_stock())
        m.goals['squad_all7']=39
        self.assertEqual(m.reserve_stock(),{f'sim/{i}' for i in range(4,8)})
        m.cats['sim/4']['retired']=True
        m.cats['sim/5']['injury']=1
        self.assertEqual(m.reserve_stock(),{'sim/6','sim/7'})

    def test_staged_regime_and_protection(self):
        a=Campaign(self.engine,self.cfg,'P4',28)
        b=Campaign(self.engine,self.cfg,'P6',28)
        self.assertEqual(a.run(14,True),b.run(14,True))
        b.cats={f'sim/{i}':cat('Main',i%2,[7]*7) for i in range(5)}
        self.assertFalse(b.established())
        b.goals['squad_all7']=14
        self.assertTrue(b.established())
        b.cats['sim/0']['held']=True
        self.assertFalse(b.confirm_redundant)
        self.assertTrue(b.precious('sim/0'))
        b.goals.clear()
        b.cats['sim/1']['held']=True
        self.assertTrue(b.established())

    def test_strict_reserves_do_not_consume_the_only_squad(self):
        m=Campaign(self.engine,self.cfg,'P7',91)
        m.cats={f'sim/{i}':cat('Main',i%2,[7]*7) for i in range(4)}
        m.day=10
        m.events=[]
        m.goals.update(all7_born=4,squad_all7=9)
        m.strict_stock=True
        m.adventure(False)
        self.assertIn(['reserve_shortage',0],m.events)
        self.assertEqual(m.total['departures'],0)
        self.assertTrue(all(not x['retired'] for x in m.cats.values()))
        m.day=m.next_trip
        m.retry_shortage=True
        m.adventure(False)
        self.assertEqual(m.next_trip,m.day+1)
        self.assertEqual(m.total['departures'],0)

    def test_adult_floor_leaves_replacements_for_next_trip(self):
        m=Campaign(self.engine,self.cfg,'P7',91)
        m.day=15
        m.events=[]
        m.goals.update(all7_born=3,squad_all7=11)
        m.cats={f'sim/{i}':cat('Main',i%2,[7 if i<4 else 4]*7) for i in range(8)}
        m.adventure(False)
        trip=next(e for e in m.events if e[0]=='trip')
        self.assertEqual(set(trip[1]),{f'sim/{i}' for i in range(4,8)})
        self.assertTrue(all(not m.cats[f'sim/{i}']['retired'] for i in range(4)))

    def test_resources_pre_hit_and_reserve(self):
        a=Campaign(self.engine,self.cfg,'P4',9)
        b=Campaign(self.engine,self.cfg,'P5',9)
        self.assertEqual(a.run(14,True),b.run(14,True))
        for m in (a,b):
            m.open={'Jack'}
            m.day=30
            m.goals['all7_born']=29
            m.cats={f'sim/{i}':cat('Main',i%2,[7]*7) for i in range(14)}
            m.coins,m.food=25,50
            m.goals.pop('shop',None)
            m.purchase()
        self.assertEqual((a.coins,b.coins),(5,25))
        b.open={'Tracy'}
        b.food=28
        b.purchase()
        self.assertGreater(b.food,28)
        self.assertEqual(b.food-28,2*(25-b.coins))

    def test_outcross_starts_after_retention(self):
        a=Campaign(self.engine,self.cfg,'D',9)
        b=Campaign(self.engine,self.cfg,'P3',9)
        self.assertEqual(a.run(14,True),b.run(14,True))
        c=next(iter(b.cats.values()))
        c['stats']=[7]*7
        b.goals['all7_born']=b.day
        self.assertFalse(b.washing())
        b.day+=1
        self.assertTrue(b.washing())
        for c in b.cats.values():
            c['stats'][0]=6
        self.assertFalse(b.washing())

    def test_diet_excludes_starvation_and_newborns(self):
        self.cfg['start']['food']=0
        c=Campaign(self.engine,self.cfg,'manual',10)
        c.cats['sim/tutorial0']['vegan']=True
        c.cats['sim/tutorial1']['parts'][3]=329
        c.run(1,False)
        self.assertEqual(c.total['eaten'],0)
        self.assertEqual(c.total['shortage_days'],0)
        self.assertEqual(c.total['births'],1)

    def test_censored_population(self):
        c=Campaign(self.engine,self.cfg,'rooms',45)
        c.cats.update({f'sim/t{i}':cat('Main',i%2,[5]*7) for i in range(80)})
        result=c.run(30,False)
        self.assertEqual(result['stopped'],1)
        self.assertEqual(result['windows']['30']['stopped'],1)
        self.assertNotIn('first_trip',result['first'])

    def test_calendar_and_eligibility(self):
        c=Campaign(self.engine,self.cfg,'rooms',34567)
        r=c.run(60,True)
        history=set()
        for day in r['trace']:
            for event in day['events']:
                if event[0]=='trip':
                    group=set(event[1])
                    self.assertNotEqual(len(group),0)
                    self.assertTrue(group.isdisjoint(history))
                    self.assertFalse(any(k.startswith('sim/tutorial') for k in group))
                    history.update(group)
        self.assertEqual(c.total['slots']+c.total['defense_conflicts'],(60-c.first_slot)//3+1)
        self.assertLessEqual(c.total['sustainable'],c.total['slots'])
        self.assertEqual(r['first']['attic'],r['first']['first_plan'])
        self.assertEqual([house_type(x) for x in (0,1,25,26,75,76)],['House1']*3+['House2']*2+['House3'])

    def test_hunger_and_unlocks(self):
        c=Campaign(self.engine,self.cfg,'manual',8)
        c.food=0;c.day=4;c.events=[]
        c.open.add('Tracy');c.coins=100;c.favor['Tracy']=1
        c.purchase()
        self.assertEqual(c.capacity,100)
        c.coins=120;c.purchase()
        self.assertEqual(c.capacity,140)
        self.assertEqual(c.food,10)
        c.pending.clear();c.open={'Butch','Tink'};c.coins=0
        c.model['clear_rates']=[0.,0.,0.]
        for i in range(4):
            c.receive(i+1)
        c.adventure(True)
        self.assertEqual(c.total['sustainable'],0)
        self.assertEqual(c.total['wipes'],1)
        self.assertEqual(c.coins,0)
        self.assertEqual(c.food,10)

    def test_never_create_all7_without_source(self):
        # No visitors, no spontaneous base-stat changes. Only two columns can reach seven.
        cats=Campaign(self.engine,self.cfg,'manual',1).cats
        rooms={'Main':room('breeding',30,comfort=10)}
        for d in range(1,10):
            result=self.engine.step(cats,rooms,15,d,dict(mode='observe'),attraction=1.,higher_stats=True)
            for item in result['kept']:
                self.assertLessEqual(item['stats'].count(7),2)
            new=newborns(cats,result['kept'],15,d)
            for k in new:
                cats[k]['age']=2
            while len(cats)>10:
                remove(cats,next(iter(cats)))
        self.assertGreater(len(cats),2)

    def test_slots_and_appeal(self):
        for seed in range(100):
            a=stray(seed,2,0,0)
            b=stray(seed,2,0,200)
            self.assertEqual(sum(a['stats']),35)
            self.assertTrue(all(x<=y<=7 for x,y in zip(a['stats'],b['stats'])))
            self.assertTrue(b['passive'])
        c=cat('Main',0,[5]*7,parts=[-1]*9+[0])
        self.assertIsNone(mutate(c,0,1,'test',0))
        self.assertTrue(mutate(c,0,2,'test',100)['full'])
        before=copy.deepcopy(c)
        self.assertIsNone(mutate(c,0,3,'test',100)['key'])
        self.assertEqual(c,before)

    def test_stray_joint_distribution(self):
        samples=[stray(1,i,0,0)['stats'] for i in range(2000)]
        self.assertTrue(all(sum(x)==35 and min(x)>=3 and max(x)<=7 for x in samples))
        self.assertTrue(any(x==[5]*7 for x in samples))
        self.assertTrue(.21<sum(7 in x for x in samples)/len(samples)<.29)
        self.assertEqual({stray(2,i,1,200)['passive'][0] for i in range(100)},
                         {'ClassPassive','StarterPassive'})

    def test_factorial_and_negative_control(self):
        before=Campaign(self.engine,self.cfg,'assisted',281001).run(14,True)
        for arm in 'ABCD':
            exp=Campaign(self.engine,self.cfg,arm,281001)
            self.assertEqual('bridges' in exp.switches,arm in 'BD')
            self.assertEqual('merge' in exp.switches,arm in 'CD')
            result=exp.run(14,True)
            self.assertEqual(len(result['trace']),14)
            if arm=='A':
                for day,values in before['windows'].items():
                    self.assertTrue(all(result['windows'][day].get(k)==v for k,v in values.items()))
            self.assertLessEqual(result['windows']['14']['same_nights'],result['windows']['14']['pair_nights'])

    def test_catalog_mutations(self):
        pools={'tail':dict(common=[403],full=[302,403])}
        for seed in range(40):
            c=cat('Lab',0,[5]*7,parts=[400,400,0]+[400]*7)
            event=mutate(c,seed,2,'cat',100,pools=pools)
            self.assertIn(c['parts'][2],[302,403])
            self.assertEqual(event['effect'],c['parts'][2]==302)
            self.assertIsNone(mutate(c,seed,3,'cat',100,pools=pools)['key'])

    def test_grinder_not_automatic_for_house_deaths(self):
        c=Campaign(self.engine,self.cfg,'manual',7)
        c.events=[]
        c.open.add('Grinder')
        c.lose('sim/tutorial0','old')
        c.lose('sim/tutorial1','battle')
        self.assertEqual(c.favor['Grinder'],1)


if __name__=='__main__':
    p=argparse.ArgumentParser()
    p.add_argument('--engine',type=Path,default=EXE)
    args,rest=p.parse_known_args()
    EXE=args.engine
    unittest.main(argv=[sys.argv[0],*rest])
