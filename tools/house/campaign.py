"""From the tutorial to Act 1. Synthetic economics and combat, real offline house kernels."""
from collections import Counter
from itertools import combinations
import math
import random

from .lab import SLOTS, cat, choice, draw, mutate, newborns, remove, room, tag


ARMS = {
    'manual': set(),
    'skilled': {'expert'},
    'rooms': {'planner'},
    'expert_rooms': {'planner','expert'},
    'stock': {'planner','stock'},
    'team': {'planner','stock','team'},
    'donation': {'planner','stock','team','donation'},
    'furniture': {'planner','stock','team','donation','furniture'},
    'assisted': {'planner','stock','team','donation','furniture','explore'},
}
for option in ('planner','stock','team','donation','furniture','explore'):
    ARMS['without_'+option] = ARMS['assisted']-{option}
for option in ('higher_stats','favor_skill','favor_part'):
    ARMS[option] = ARMS['assisted']|{option}
for k,flags in [('A',set()),('B',{'bridges'}),('C',{'merge'}),('D',{'bridges','merge'})]:
    ARMS[k]=ARMS['assisted']|flags

ARMS['P3']=ARMS['D']|{'wash'}
ARMS['P4']=ARMS['P3']|{'dual'}
ARMS['P5']=ARMS['P4']|{'resources'}
ARMS['P6']=ARMS['P5']|{'squad_first'}
ARMS['P7']=ARMS['P6']|{'sustain_squad'}
FRANK = (1,26,76,176)
JACK = (1,11,31,61)
OUTCOMES = ('sustainable','departures','full_teams','short_teams','clears','wipes','shortage_days',
    'rescued','starved','missed','adopted','births','candidates','inbred','moves','releases','injuries',
    'battle_deaths','fights','deaths','defense_wins','defense_losses','moves_by_hand','mutations','room_effects',
    'trip_mutations','inherited_mutations','skill_inherited','target_births','full_pool','all7_born',
    'best_stats','living','healthy_fresh','ready_all7','food','capacity','coins','appeal','rooms','supplied_stats',
    'Tink','Frank','Jack','Tracy','Butch','Grinder','mean_power','held','lost_last','spending','confirmations',
    'slots','defense_conflicts','donations','release_fresh','mean_coi','outsiders','all7_in_house',
    'covered_nights','pair_nights','same_nights','joint_children','lost_pairs','five_born','six_born',
    'five_tink','six_tink','low_coi_all7','all7_coi_sum','max_coverage_streak','low_pair_nights')
GOALS = ('four','first_trip','attic','first_plan','first_move','third_room','base_view','lineage_view',
         'effects','all_stats','all7_stray','all7_born','pair_all7','squad_all7','skill_and_part','defense',
         'joint_pair','joint_room','joint_child','usable_all7','low_usable_all7','coverage_lost')


def seven_pairs(cats, young=False):
    pool=[(k,c,sum(1<<i for i,x in enumerate(c['stats']) if x==7)) for k,c in cats.items()
          if (young or c['age']>=2) and not c.get('sterile')]
    return [(a,b) for (a,x,u),(b,y,v) in combinations(pool,2) if x['sex']!=y['sex'] and u|v==127]


def validate(cfg):
    start, model, player = (cfg[x] for x in ('start','model','player'))
    data=cfg.get('calibration')
    if data:
        if (data.get('build')!='27561992' or len(data['challenges'])!=3 or
                set(data['pools'])!=set(SLOTS) or data['target_tail'] not in data['pools']['tail']['full'] or
                any(not pool['common'] or not set(pool['common'])<=set(pool['full']) for pool in data['pools'].values())):
            raise ValueError('Incompatible campaign calibration')
    if len(start['founders'])!=2 or not 0<=start['food']<=100 or start['coins']<0 or not 1<=start['sunday']<=7:
        raise ValueError('Invalid tutorial state')
    if (not 1<=player['trip_interval']<=30 or not 0<=player['move_budget']<=32 or
            not 6<=player['population']<=48 or player['buy_price']<=0 or player['npc_unlocks'] not in ('build','wiki')
            or not set(player['priority'])<=set(('Tink','Frank','Tracy','Jack','Butch'))):
        raise ValueError('Invalid player rules')
    if (model['battle'] not in ('fixed','feedback') or len(model['clear_rates'])!=3 or
            not 0<=model['normal_battles']<=10 or not 0<=model['fertility']<=1.4):
        raise ValueError('Invalid model')
    probabilities=[player['adherence'],*model['clear_rates']]+[model[k] for k in
        ('injury','death','trip_mutation','defense_win','room_fight','attraction',
         'effect_share','furniture_drop')]
    if any(not 0<=v<=1 for v in probabilities+[model.get('stray_point_rate',0)]) or not cfg['furniture'] or any(len(x)!=5 for x in cfg['furniture']):
        raise ValueError('Invalid probability or furniture')
    for c in start['founders']:
        if len(c['stats'])!=7 or min(c['stats'])<3 or max(c['stats'])>7 or c['age']<2:
            raise ValueError('Invalid tutorial founder')


def stray(seed, day, ordinal, appeal, rate=None):
    """BC004..BC075 retries out-of-bounds rolls. AF7FF clamps only the bonus pass."""
    rng=random.Random(tag(seed,day,'stray',ordinal))
    stats=[5]*7
    for count,low,high in [(7,4,6),(1,3,7)]:
        for _ in range(1000):
            trial=stats.copy()
            for i in range(count):
                trial[int(7*rng.random())]+=1
            for i in range(count):
                trial[int(7*rng.random())]-=1
            if min(trial)>=low and max(trial)<=high:
                stats=trial
                break
    appeal=max(0,appeal)
    sex=int(rng.random()<.5)
    active=rng.random()<appeal/100
    passive=rng.random()<appeal/200
    class_passive=rng.random()<.5
    lower,upper=(.05,.10) if rate is None else (rate,rate)
    points=math.floor(lower*appeal+rng.random()*(1+(upper-lower)*appeal))
    for _ in range(points):
        i=rng.randrange(7)
        stats[i]=min(7,stats[i]+1)
    return cat('Main',sex,stats,active=['ClassActive' if active else 'Starter'],
               passive=[('ClassPassive' if class_passive else 'StarterPassive')] if passive else [],origin='stray')


def healthy(c):
    return c['age']>=2 and not c['injury'] and not c.get('disorder')


def fresh(c):
    return c['age']>=2 and not c['retired'] and not c.get('locked')


def eats(c):
    # Synthetic unknown (-1) consumes one. Do not generate an exemption by extrapolating a late save.
    return not c.get('vegan',False) and c['parts'][3] not in (-2,4294967294,329)


def power(c):
    return sum(c['stats'])+1.5*sum(v>0 for v in c['parts'])+len(c['active'])+len(c['passive'])-3*c['injury']-3*c.get('disorder',False)


def pair(cats, exclude=(), max_kin=.25):
    adults=[k for k,c in cats.items() if k not in exclude and c['age']>=2 and not c.get('sterile')]
    return any(cats[a]['sex']!=cats[b]['sex'] and cats[a]['kin'].get(b,0)<max_kin for a,b in combinations(adults,2))


def house_type(favor):
    return 'House3' if favor>=76 else 'House2' if favor>=26 else 'House1'


def arrange(cats, rooms, budget, expert=False, pedigree=False):
    """Manual controls. Balance adults by sex, optionally pair complementary parents."""
    desired={}
    counts=Counter()
    names=sorted(rooms,key=lambda k:(-rooms[k]['stim'],-rooms[k]['comfort'],k))
    for key,c in cats.items():
        if c.get('locked') or c.get('held'):
            desired[key]=c['room']
            counts[c['room']]+=1
    if expert:
        pairs=[]
        for (a,x),(b,y) in combinations(cats.items(),2):
            if x['age']>=2 and y['age']>=2 and x['sex']!=y['sex']:
                score=sum(max(l,r) for l,r in zip(x['stats'],y['stats']))
                pairs.append((-(score-30*x['kin'].get(b,0)*pedigree),a,b))
        for _,a,b in sorted(pairs):
            if a in desired or b in desired:
                continue
            dest=min(names,key=lambda r: counts[r]-.25*rooms[r]['stim'])
            desired[a]=desired[b]=dest
            counts[dest]+=2
    sexes=Counter()
    for key,c in sorted(cats.items(),key=lambda kv:(kv[1]['age']==1,kv[0])):
        if key in desired:
            continue
        dest=min(names,key=lambda r:(counts[r]+sexes[r,c['sex']],r!=c['room'],r))
        desired[key]=dest
        counts[dest]+=1
        sexes[dest,c['sex']]+=1
    moves=[]
    for key,to in desired.items():
        c=cats[key]
        if len(moves)<budget and c['room']!=to:
            moves.append(dict(id=key,reason='manual',**{'from':c['room'],'to':to}))
            c.update(room=to,stay=0)
    return moves


class Campaign:
    def __init__(self, engine, config, arm, seed):
        self.engine,self.cfg,self.arm,self.seed=engine,config,arm,seed
        self.model,self.player=config['model'],config['player']
        self.switches=ARMS[arm]
        self.lineage_headroom=None
        self.standard_shop=False
        self.strict_stock=False
        self.retry_shortage=False
        self.buffer_days=7
        self.confirm_redundant=False
        self.review_queue=[]
        self.audit=arm in ('A','B','C','D','P3','P4','P5','P6','P7')
        self.bridges=set()
        self.streak=0
        self.data=config.get('calibration',{})
        self.tail=self.data.get('target_tail',800)
        start=config['start']
        self.food,self.coins=start['food'],start['coins']
        self.capacity=100
        self.cats={}
        sex=int(draw(seed,'tutorial')<.5)
        for i,founder in enumerate(start['founders']):
            self.cats['sim/tutorial'+str(i)]=cat('Main',sex^i,**founder,retired=True,origin='tutorial',depth=0)
        self.rooms={'Main':room('breeding',100)}
        self.items=[]
        self.shop=[]
        self.favor=Counter()
        self.open={'Butch','Tink'}
        self.pending=set()
        self.progress=0
        self.boss=0
        self.appeal=0
        self.goals={}
        self.total=Counter()
        self.checkpoints={}
        self.first_slot=None
        self.next_trip=None
        self.day=0
        self.trace=[]

    def mark(self,name,value=True):
        if value:
            self.goals.setdefault(name,self.day)

    def add_food(self,amount):
        excess=max(0,self.food+amount-self.capacity)
        self.total['overflow']+=excess
        self.total['food_gained']+=amount
        self.food+=amount-excess

    def spend(self,amount):
        assert 0<=amount<=self.coins
        self.coins-=amount
        self.total['spending']+=amount

    def lose(self,cid,why):
        if self.audit:
            pairs=seven_pairs(self.cats,True)
            if pairs and all(cid in pair for pair in pairs):
                self.total['lost_pairs']+=1
                self.events.append(['break',cid,why])
            n=self.cats[cid]['stats'].count(7)
            if why=='donate_Tink' and n in (5,6):
                self.total['five_tink' if n==5 else 'six_tink']+=1
        c=remove(self.cats,cid)
        self.total['exits']+=1
        if why in ('battle','starved','old','fight','boss'):
            self.total['deaths']+=1
            if 'Grinder' in self.open and why=='battle':
                self.favor['Grinder']+=1
        self.events.append([why,cid])
        if c['parts'][2]==self.tail and not any(x['parts'][2]==self.tail for x in self.cats.values()):
            self.total['lost_last']+=1

    def receive(self,ordinal=0):
        c=stray(self.seed,self.day,ordinal,self.appeal,self.model.get('stray_point_rate'))
        self.total['visitors']+=1
        self.mark('all7_stray',min(c['stats'])==7)
        emergency=ordinal>0
        if not emergency and sum(map(fresh,self.cats.values()))>=4:
            if len(self.cats)>=self.player['population']:
                missing=any(x==7 and all(o['stats'][i]!=7 for o in self.cats.values()) for i,x in enumerate(c['stats']))
                # Only the optional extra outsider slot is capped. Ordinary
                # admissions, emergency rescue and missing-stat rules are unchanged.
                room_for_line=not self.on('dual') or self.dual_room_plan()
                if self.on('resources') and self.washing():
                    room_for_line=len(self.cats)<self.player['population']+5
                outcross=room_for_line and self.washing() and self.food>=len(self.cats)+1 and any(
                    x['sex']!=c['sex'] and min(x['stats'])==7 for x in self.cats.values())
                if not (self.on('stock') and missing or outcross):
                    return
        key=f'sim/s{self.day}/{ordinal}'
        assert key not in self.cats
        c['rescued']=emergency
        c['room']=min(self.rooms,key=lambda k:sum(o['room']==k for o in self.cats.values()))
        self.cats[key]=c
        self.total['adopted']+=1
        self.total['rescued']+=int(emergency)
        self.events.append(['rescue' if emergency else 'admit',key,c['stats']])

    def on(self,flag):
        if flag=='resources' and 'squad_first' in self.switches and not self.established():
            return False
        return flag in self.switches and draw(self.seed,self.day,'adherence',flag)<self.player['adherence']

    def established(self):
        return ('squad_all7' in self.goals or len(self.cats)>=self.player['population']+8
                or sum(bool(c.get('held')) for c in self.cats.values())>=2)

    def washing(self):
        return (self.on('wash') and self.goals.get('all7_born',self.day)<self.day
                and any(min(c['stats'])==7 for c in self.cats.values()))

    def dual_room_plan(self):
        # Optional synthetic player sensitivity only. Keep the reserves,
        # but switch room scoring back to P3 at the configured headroom.
        return self.on('dual') and (self.lineage_headroom is None or
                                   len(self.cats)<self.player['population']+self.lineage_headroom)

    def precious(self,key):
        c=self.cats[key]
        if key in self.bridges:
            return True
        if c.get('held'):
            return True
        other=[v for k,v in self.cats.items() if k!=key]
        if self.on('stock') or self.on('expert'):
            if any(x==7 and all(o['stats'][i]!=7 for o in other) for i,x in enumerate(c['stats'])):
                return True
            if c['parts'][2]==self.tail and not any(o['parts'][2]==self.tail for o in other):
                return True
        return False

    def reserve_stock(self):
        roster=set() if self.on('sustain_squad') and 'squad_all7' in self.goals else None
        self.bridges=self.engine.seven_reserve(self.cats,self.washing(),self.on('dual'),self.on('resources'),
                                              self.player['population'] if self.on('squad_first') else 0,roster)
        return roster or set()

    def donate(self):
        roster=set()
        if self.on('bridges'):
            roster=self.reserve_stock()
            self.events.append(['donation_reserve',sorted(self.bridges)])
        n=self.player['population']
        if self.confirm_redundant and self.on('squad_first') and len(self.cats)>=n+5:
            if self.on('sustain_squad'):
                # Review the current roster, before purchases and the night draw.
                # This branch is only used for explicitly simulated consent.
                preview=self.engine.step(self.cats,self.rooms,self.seed,self.day,
                    dict(mode='observe',moves=0,targets=[f'tail:{self.tail}']),
                    house_type(self.favor['Frank']),self.model['attraction'],review_only=True,
                    plan=False,dual=True,wash=self.washing(),lineage_target=n,squad_first=True,
                    sustain_squad=True,stock=self.food,demand=sum(map(eats,self.cats.values())))
                self.review_queue=preview.get('overload_review',[])
            for row in self.review_queue:
                key=row['id']
                c=self.cats.get(key)
                if (not c or not c.get('held') or c.get('locked') or key in self.bridges
                        or c['parts'][2]!=self.tail or not healthy(c)
                        or row['trait']!=f'tail:{self.tail}'):
                    continue
                backups=[self.cats[k] for k in row['backups'] if k in self.cats]
                if any(sum(x['sex']==sex and x.get('held',False) and healthy(x)
                           and x['parts'][2]==self.tail for x in backups)<2 for sex in (0,1)):
                    continue
                c.update(held=False,reviewed_tail=self.tail)
                self.events.append(['confirmed_duplicate',key,row['backups']])
        self.review_queue=[]
        def recipient(c,name):
            if name=='Frank':
                return c['retired'] and self.favor[name]<176
            if name=='Tink':
                return c['age']==1
            if name=='Jack':
                return c['injury']>0 and self.favor[name]<61
            if name=='Tracy':
                return c['age']>=5 and self.favor[name]<181
            if name=='Butch':
                depth=0 if not self.favor[name] else 2 if self.favor[name]<11 else 3
                return c['retired'] and c.get('depth',0)>=depth and self.favor[name]<21
            return False
        # One player decision per identity. The Mod has no donation call.
        order=self.player['priority']
        for key in sorted(self.cats,key=lambda k:(power(self.cats[k]),k)):
            c=self.cats[key]
            if len(self.cats)<=5 or self.precious(key):
                continue
            if c['age']>=2 and pair(self.cats) and not pair(self.cats,{key}):
                continue
            floor=4
            if roster and len(self.cats)<=n+4:
                floor=min(n,4+len(roster))
            if not c['retired'] and sum(not x['retired'] for x in self.cats.values())<=floor:
                continue
            if self.boss and c['retired'] and sum(x['retired'] for x in self.cats.values())<=4:
                continue
            surplus=len(self.cats)>n
            for name in order:
                if name not in self.open or not recipient(c,name):
                    continue
                early=(name=='Frank' and self.favor[name]==0 or name=='Tink' and len(self.cats)>=10
                       or name in ('Jack','Tracy','Butch') and self.favor[name]==0 and len(self.cats)>=9)
                if self.on('donation') and (c['retired'] or c['injury']) and self.favor[name]<1:
                    early=True
                if not (early or surplus):
                    continue
                self.favor[name]+=1
                self.total['donations']+=1
                self.total['confirmations']+=1
                self.lose(key,'donate_'+name)
                break
            else:
                if surplus:
                    self.total['release_fresh']+=not c['retired']
                    self.lose(key,'release')
                    self.total['releases']+=1
        self.mark('base_view',self.favor['Tink']>=11)
        self.mark('lineage_view',self.favor['Tink']>=21)
        for i,threshold in enumerate(FRANK):
            name=('Attic','Small','Upstairs','Loft')[i]
            if self.favor['Frank']>=threshold and name not in self.rooms:
                self.rooms[name]=room('breeding',100)
                self.events.append(['unlock',name])
        self.mark('attic','Attic' in self.rooms)
        self.mark('third_room',len(self.rooms)>=3)

    def defend(self):
        if self.day==self.next_trip:
            self.total['defense_conflicts']+=1
            self.next_trip+=self.player['trip_interval']
        group=sorted(self.cats,key=lambda k:(not self.cats[k]['retired'],-power(self.cats[k]),k))
        group=[x for x in group if self.cats[x]['age']>=2][:4]
        won=draw(self.seed,self.day,'defense')<self.model['defense_win']*len(group)/4
        self.total['defense_wins' if won else 'defense_losses']+=1
        self.mark('defense')
        self.boss=0 if won else self.day+choice(list(range(self.data.get('cooldown',[3,7])[0],
                                                        self.data.get('cooldown',[3,7])[1]+1)),self.seed,self.day,'rematch')
        self.events.append(['defense',group,won])
        if not won and group:
            self.lose(group[-1],'boss')

    def adventure(self, emergency):
        available=[k for k,c in self.cats.items() if fresh(c)]
        self.mark('four',len(available)>=4)
        if self.first_slot is None and len(available)>=4:
            self.first_slot=self.next_trip=self.day
        scheduled=self.next_trip==self.day
        if scheduled:
            self.next_trip+=self.player['trip_interval']
            self.total['slots']+=1
        if not scheduled and not emergency:
            return
        if scheduled and len(available)<4:
            self.total['missed']+=1
        if not available or (not emergency and len(available)<4):
            return
        ordered=sorted(available,key=lambda k:(-power(self.cats[k]),k))
        roster=set()
        if self.on('bridges'):
            roster=self.reserve_stock()
            ordered.sort(key=lambda k:(k in roster,k in self.bridges))
            if roster:
                self.events.append(['squad_reserve',sorted(roster)])
            self.events.append(['team_reserve',sorted(self.bridges)])
            if self.strict_stock and self.goals.get('all7_born',self.day)<self.day:
                ordered=[k for k in ordered if k not in self.bridges and not self.cats[k].get('held')]
                if len(ordered)<4 and (not ordered or not emergency):
                    if scheduled:self.total['missed']+=1
                    if scheduled and self.retry_shortage:
                        self.next_trip=self.day+1
                    self.events.append(['reserve_shortage',len(ordered)])
                    return
        team=ordered[:4]
        if self.on('team') and len(ordered)>4:
            # Honor a whole-team risk warning if a near-equivalent substitute exists.
            for reserve in ordered[4:]:
                if pair(self.cats,team) and not any(self.precious(k) for k in team):
                    break
                for pos,k in enumerate(team):
                    if not self.precious(reserve) and (self.precious(k) or not pair(self.cats,team)):
                        swap=team.copy()
                        swap[pos]=reserve
                        if pair(self.cats,swap):
                            team=swap
                            break
        if roster and not pair(self.cats,team):
            # Keep a compatible pair at home if one substitution suffices
            # without spending another squad or protected slot.
            choices=[]
            for outgoing in team:
                for incoming in ordered:
                    if incoming in team or incoming in roster or (self.precious(incoming) and not self.precious(outgoing)):
                        continue
                    swap=[incoming if k==outgoing else k for k in team]
                    if pair(self.cats,swap):
                        choices.append((power(self.cats[outgoing])-power(self.cats[incoming]),swap))
            if choices:
                team=min(choices)[1]
        assert len(set(team))==len(team) and all(fresh(self.cats[k]) for k in team)
        rescued=any(self.cats[k].get('rescued',False) for k in team)
        self.mark('first_trip')
        self.total['departures']+=1
        self.total['full_teams' if len(team)==4 else 'short_teams']+=1
        if scheduled and not rescued and len(team)==4 and self.food>=sum(eats(c) for k,c in self.cats.items() if k not in team) and pair(self.cats,team):
            self.total['sustainable']+=1
        initial_power=sum(power(self.cats[k]) for k in team)/4
        self.total['power']+=initial_power
        route=self.progress if self.progress<5 else 5
        hard=route>=3
        depth=(1,2,3,1,2,3)[route]
        chapters=(['AlleyHard','Junkyard','Boneyard'] if hard else ['Alley','Sewers','Caves'])[:depth]
        pending_food,pending_coins=0,0
        survivors=list(team)
        result='return'
        credit=0
        key=self.seed,self.day,'trip'
        for i,chapter in enumerate(chapters):
            chance=self.model['clear_rates'][i]-(.06 if hard else 0)
            if self.model['battle']=='feedback':
                chance+=self.model['strength_slope']*(sum(power(self.cats[k]) for k in survivors)/4-36)
            if draw(*key,i,'clear')>=max(0.,min(1.,chance)):
                if credit and draw(*key,i,'retreat')<.5:
                    result='retreat'
                    break
                result='wipe'
                for k in survivors:
                    self.lose(k,'battle')
                    self.total['battle_deaths']+=1
                survivors=[]
                break
            credit+=1
            # First-act room rewards, raw bounds. Luck, events and actual route length are approximated.
            rng=random.Random(tag(*key,i,'loot'))
            if self.data:
                table=self.data['challenges'][i]
                kinds=['normal']*self.model['normal_battles']
                if hard and i==0 and kinds:
                    kinds[0]='hard'
                for kind in kinds+['miniboss','boss']:
                    pending_food+=rng.randint(*table[kind]['food'])*table['food_factor']
                    pending_coins+=rng.randint(*table[kind]['coins'])*table['coins_factor']
                pending_food=int(pending_food)
            else:
                for _ in range(self.model['normal_battles']):
                    pending_food+=rng.randint(4,7) if hard and i==0 else rng.randint(1,3)
                    pending_coins+=rng.randint(1,6)
                pending_food+=rng.randint(*[(2,5),(4,8),(5,10)][i])+rng.randint(*[(5,8),(6,12),(10,15)][i])
                pending_coins+=rng.randint(10,20)+rng.randint(10,20)
            for k in survivors.copy():
                if len(survivors)>1 and draw(*key,k,i,'dead')<self.model['death']:
                    survivors.remove(k)
                    self.lose(k,'battle')
                    self.total['battle_deaths']+=1
        self.events.append(['trip',team,chapters,result,credit])
        if not survivors:
            self.total['wipes']+=1
            if 'Frank' in self.open:
                self.pending.add('Grinder')
            if 'Grinder' in self.open:
                thresholds=self.data.get('thresholds',{}).get('OrganGrinder',[1,11,36,86,161,261,411])
                fraction=.2+.05*sum(self.favor['Grinder']>=t for t in thresholds[1:])
                self.add_food(int(pending_food*fraction))
                amount=int(pending_coins*(1 if self.data else .5)*fraction)
                self.coins+=amount
                self.total['earned']+=amount
            return
        if result=='return':
            self.total['clears']+=1
            self.progress=min(5,self.progress+1)
            if route==5 and not self.boss and 'defense' not in self.goals:
                self.boss=self.day+self.data.get('lead',7)
        self.total['chapters']+=credit
        self.add_food(pending_food)
        earned=int(pending_coins) if self.data else pending_coins//2
        self.events.append(['loot',pending_food,earned])
        self.coins+=earned
        self.total['earned']+=earned
        if credit:
            self.pending.add('Frank')
        loot=draw(*key,'furniture')<self.model['furniture_drop']
        if loot:
            self.items.append(choice(self.cfg['furniture'],*key,'drop'))
        if self.player['npc_unlocks']=='build':
            if 'Frank' in self.open and result=='return':
                self.pending.add('Tracy')
            if 'Tracy' in self.open and result=='return':
                self.pending.add('Jack')
        else:
            if self.progress>=2:
                self.pending.add('Tracy')
            if self.items or self.progress>=4:
                self.pending.add('Jack')
        for k in survivors:
            c=self.cats[k]
            c.update(retired=True,depth=credit)
            c['active']=sorted(set(c['active']+['ClassActive']))
            if credit>1:
                c['passive']=sorted(set(c['passive']+['ClassPassive']))
            if draw(*key,k,'hurt')<1-(1-self.model['injury'])**credit:
                c['injury']+=1
                self.total['injuries']+=1
            if draw(*key,k,'mutate')<self.model['trip_mutation']:
                event=mutate(c,self.seed,self.day,k+'/trip',100,full_chance=self.model['effect_share'],pools=self.data.get('pools'))
                if event and event['key']:
                    self.total['trip_mutations']+=1
                    self.events.append(['trip_part',k,event['key']])

    def purchase(self):
        # Reserve enough to buy three days of rations, without increasing
        # merchant supply, income or coins. Only the synthetic player shops.
        reserve=0
        if not self.standard_shop and self.washing() and self.on('resources'):
            reserve=5*((3*sum(map(eats,self.cats.values()))+9)//10)
        if self.retry_shortage and self.goals.get('all7_born',self.day)<self.day:
            reserve=5*((self.buffer_days*sum(map(eats,self.cats.values()))+9)//10)
        if 'Tracy' in self.open:
            boxes=min(10, (self.favor['Tracy']+19)//20)
            if self.capacity<100+40*boxes and self.coins>=max(120,100+reserve):
                self.spend(100)
                self.capacity+=40
            offered=1+sum(draw(self.seed,self.day,i,'shop_food')<5/6 for i in range(
                2-int(self.favor['Tracy']>=41)-int(self.favor['Tracy']>=91)))
            while self.food<min(self.capacity,(3 if reserve else 2)*sum(map(eats,self.cats.values()))) and self.coins>=5 and offered:
                self.spend(5)
                self.add_food(10)
                offered-=1
        if 'Jack' in self.open:
            if 'shop' not in self.goals or (self.day-self.cfg['start']['sunday'])%7==0:
                self.mark('shop')
                self.shop=[choice(self.cfg['furniture'],self.seed,self.day,'Jack',i)
                           for i in range(2+sum(self.favor['Jack']>=t for t in JACK))]
            price=self.player['buy_price']
            while self.shop and self.coins>=price+max(5,reserve) and self.food>=2*sum(map(eats,self.cats.values())):
                self.spend(price)
                self.items.append(self.shop.pop(0))
        self.appeal=0
        for r in self.rooms.values():
            r.update(comfort=0,stim=0,health=0,evo=0,role='breeding')
        names=list(self.rooms)
        for i,item in enumerate(self.items):
            a,comfort,stim,health,evo=item
            dest=names[i%len(names)]
            if self.on('expert') or self.on('furniture'):
                if stim>0:
                    dest='Main'
                elif evo and len(names)>1:
                    dest='Attic'
                elif comfort>0:
                    dest=min(names,key=lambda k:self.rooms[k]['comfort'])
            self.appeal+=a
            r=self.rooms[dest]
            for key,val in zip(('comfort','stim','health','evo'),(comfort,stim,health,evo)):
                r[key]+=val
        if 'Attic' in self.rooms and self.rooms['Attic']['evo']>0:
            self.rooms['Attic']['role']='mutation'

    def end_day(self):
        budget=self.player['move_budget']
        scripted=self.day==1 and self.cfg['start']['scripted']
        use_planner=self.on('planner') and len(self.rooms)>1
        moves=[]
        if not use_planner and len(self.rooms)>1:
            moves=arrange(self.cats,self.rooms,budget,self.on('expert'),self.favor['Tink']>=21)
            self.total['moves_by_hand']+=len(moves)
        for c in self.cats.values():
            c['fertility']=self.model['fertility']
        current_seed=self.seed
        eaters=[k for k,c in self.cats.items() if eats(c)]
        explore=self.on('explore') and any(r['role']=='mutation' for r in self.rooms.values())
        opts=dict(mode='target' if explore else 'observe',moves=budget-len(moves),targets=[f'tail:{self.tail}'] if explore else [])
        result=self.engine.step(self.cats,self.rooms,current_seed,self.day,opts,house_type(self.favor['Frank']),
                                self.model['attraction'],plan=use_planner,scripted=scripted,
                                shortage=self.food<len(eaters),iterations=self.model['iterations'],target_tail=self.tail,
                                plan_all7_routes=self.on('merge'),wash=self.washing(),dual=self.dual_room_plan(),
                                lineage_target=self.player['population'] if self.on('resources') or self.on('squad_first') else 0,
                                stock=self.food,demand=len(eaters),squad_first=self.on('squad_first'),
                                squad_seen='squad_all7' in self.goals,
                                **{k:self.on(k) for k in ('higher_stats','favor_skill','favor_part')})
        self.review_queue=result.get('overload_review',[])
        if result.get('lineage_pressure'):
            self.events.append(['lineage_pressure',result['lineage_pressure'],len(self.cats),self.food,len(eaters)])
        if self.audit:
            pairs=seven_pairs(self.cats)
            same=[(a,b) for a,b in pairs if self.cats[a]['room']==self.cats[b]['room']]
            joint=sum(1 for b in result['kept'] if tuple(b['parents']) in same or tuple(reversed(b['parents'])) in same)
            self.mark('joint_pair',bool(pairs))
            self.mark('joint_room',bool(same))
            self.mark('joint_child',bool(joint))
            self.total['pair_nights']+=bool(pairs)
            self.total['same_nights']+=bool(same)
            self.total['low_pair_nights']+=any(self.cats[a]['kin'].get(b,0)<.125 for a,b in pairs)
            self.total['joint_children']+=joint
            self.events.append(['pair_counts',len(pairs),len(same),joint])
        moves+=result['moves']
        self.total['moves']+=len(moves)
        self.total['blocked']+=result['blocked']
        self.mark('first_plan',result['planned'])
        self.mark('first_move',bool(moves))
        if moves:
            self.events.append(['moves',[[x['id'],x['to'],x['reason']] for x in moves]])
        self.total['candidates']+=result['candidates']
        # Food is paid by the old cohort. Apply starvation deaths after resolving
        # their final births, so ancestry can still be computed.
        deficit=max(0,len(eaters)-self.food)
        self.total['shortage_days']+=int(deficit>0)
        self.total['eaten']+=min(self.food,len(eaters))
        self.food=max(0,self.food-len(eaters))
        hungry=set(sorted(eaters,key=lambda k:draw(self.seed,self.day,k,'feed'))[:deficit])
        die={}
        for k,c in self.cats.items():
            if k in hungry and c.get('hungry',False):
                die[k]='starved'
                self.total['starved']+=1
            c['hungry']=k in hungry
            c['age']+=1
            h=self.rooms[c['room']]['health']
            if c['injury'] and draw(self.seed,self.day,k,'heal')<min(1,.08+h*.01):
                c['injury']-=1
            if c['age']>=20+h and draw(self.seed,self.day,k,'age')<.09:
                die.setdefault(k,'old')
        for name,r in self.rooms.items():
            group=[k for k,c in self.cats.items() if c['room']==name and c['age']>2 and k not in die]
            comfort=r['comfort']-max(0,len(group)-4)
            if not scripted and len(group)>=2 and draw(self.seed,self.day,name,'fight')<self.model['room_fight']*max(0,1-comfort*.1):
                self.total['fights']+=1
                victim=choice(sorted(group),self.seed,self.day,name,'victim')
                if draw(self.seed,self.day,name,'fatal')<.08:
                    die[victim]='fight'
                else:
                    self.cats[victim]['injury']+=1
        born=newborns(self.cats,result['kept'],self.seed,self.day)
        self.total['births']+=len(born)
        for cid in born:
            c=self.cats[cid]
            c['origin']='birth'
            self.total['inbred']+=c['coi']>=.125
            if self.audit:
                n=c['stats'].count(7)
                self.total['five_born']+=n==5
                self.total['six_born']+=n==6
                if n==7:
                    self.total['all7_coi_sum']+=c['coi']
                    self.total['low_coi_all7']+=c['coi']<.125
                    if 'all7_born' not in self.goals:
                        self.first_coi=c['coi']
            self.total['coi_sum']+=c['coi']
            self.total['inherited_mutations']+=any(v>0 for v in c['parts'])
            self.total['skill_inherited']+=int('ClassActive' in c['active'])
            self.total['target_births']+=c['parts'][2]==self.tail
            self.mark('skill_and_part',c['parts'][2]==self.tail and 'ClassActive' in c['active'])
            if min(c['stats'])==7:
                self.mark('all7_born')
                self.total['all7_born']+=1
            self.events.append(['born',cid,c['parents'],c['stats']])
        for k,why in die.items():
            self.lose(k,why)
        for k,c in self.cats.items():
            r=self.rooms[c['room']]
            c['stay']=c['stay']+1 if r['role']=='mutation' else 0
            event=mutate(c,self.seed,self.day,k,r['evo'],full_chance=self.model['effect_share'],pools=self.data.get('pools'))
            if event:
                self.total['full_pool']+=event['full']
                if event['key']:
                    self.total['mutations']+=1
                    self.total['room_effects']+=event['effect']
                    self.mark('effects',event['effect'])
                    self.events.append(['room_part',k,event['key']])
            if c['parts'][2]!=self.tail:
                c.pop('reviewed_tail',None)
            if self.on('explore') and c['parts'][2]==self.tail and not c.get('held') and c.get('reviewed_tail')!=self.tail:
                c.update(held=True,since=self.day,discoveries=[f'tail:{self.tail}'])

    def observe(self):
        cats=list(self.cats.values())
        best=[c for c in cats if min(c['stats'])==7 and healthy(c)]
        self.mark('pair_all7',len({c['sex'] for c in best})>=2)
        self.mark('squad_all7',sum(map(fresh,best))>=4)
        cover=sum(any(c['stats'][k]==7 and healthy(c) for c in cats) for k in range(7))
        self.mark('all_stats',cover==7)
        if self.audit:
            self.streak=self.streak+1 if cover==7 else 0
            self.total['covered_nights']+=cover==7
            self.total['max_coverage_streak']=max(self.streak,self.total['max_coverage_streak'])
            self.mark('coverage_lost','all_stats' in self.goals and cover<7)
            self.mark('usable_all7',any(c.get('origin')=='birth' for c in best))
            self.mark('low_usable_all7',any(c.get('origin')=='birth' and c['coi']<.125 for c in best))
        return dict(self.total,**self.favor,living=len(cats),healthy_fresh=sum(healthy(c) and fresh(c) for c in cats),
                    ready_all7=sum(map(fresh,best)),best_stats=max([sum(c['stats']) for c in cats] or [0]),
                    food=self.food,capacity=self.capacity,coins=self.coins,appeal=self.appeal,rooms=len(self.rooms),
                    supplied_stats=cover,mean_power=self.total['power']/max(1,self.total['departures']),
                    held=sum(c.get('held',False) for c in cats),
                    all7_in_house=len(best),outsiders=sum(c.get('origin')=='stray' for c in cats),
                    mean_coi=self.total['coi_sum']/max(1,self.total['births']))

    def run(self, days, trace):
        fingerprints=[]
        stopped=None
        for d in range(1,days+1):
            self.day=d
            self.events=[]
            if len(self.cats)>80:
                stopped=d
                # Keep the path in all denominators. Do not grant resources
                # or further milestones beyond the last completed night.
                for window in (1,3,7,14,30,60,100,days):
                    if d<=window<=days:
                        self.checkpoints[str(window)]=(status if d>1 else {})|{'stopped':1}
                break
            if d>1:
                for c in self.cats.values():
                    c['rescued']=False
                for name in sorted(self.pending-self.open):
                    self.events.append(['npc',name])
                self.open.update(self.pending)
                self.pending.clear()
                dry=self.food==0
                self.receive()
                rescue=0
                if dry:
                    while sum(map(fresh,self.cats.values()))<4:
                        rescue+=1
                        self.receive(rescue)
                if self.boss==self.day:
                    self.defend()
                else:
                    self.adventure(dry)
                self.donate()
                self.purchase()
            self.end_day()
            assert self.food==self.cfg['start']['food']+self.total['food_gained']-self.total['overflow']-self.total['eaten']
            assert self.coins==self.cfg['start']['coins']+self.total['earned']-self.total['spending']>=0
            assert len(self.cats)==2+self.total['adopted']+self.total['births']-self.total['exits']
            assert 0<=self.food<=self.capacity
            status=self.observe()
            fingerprints.append(tag(self.events,status))
            if trace or self.audit:
                self.trace.append(dict(day=d,events=self.events,values=status))
            if d in (1,3,7,14,30,60,100,days):
                self.checkpoints[str(d)]=status
        if self.audit:
            return dict(seed=self.seed,first=self.goals,first_coi=getattr(self,'first_coi',None),
                        windows=self.checkpoints,trace=self.trace,stopped=stopped,prefix=fingerprints)
        return dict(seed=self.seed,first=self.goals,windows=self.checkpoints,trace=self.trace,
                    stopped=stopped,prefix=fingerprints)
