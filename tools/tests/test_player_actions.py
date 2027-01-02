"""Isolated stock, review and stop-on-mismatch checks."""
import sys
import tempfile
import unittest
from copy import deepcopy
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from house import player_actions as player


class PlayerActions(unittest.TestCase):
    def setUp(self):
        self.item=dict(type_id="special_sexed",instance_id="7",room_id="",locked=False,
            special_effects=[dict(id="PreventIncest",value=1)],native_effect_multiplier=1,
            placement_rules=dict(anchor=[12,12],collision_cells_raw=[1]+[0]*575))
        room=dict(id="A",native_birth_rules=dict(kinship_aversion=0,kinship_aversion_effect_enum=39,
            prevent_kittens=0,breed_suppression=0),geometry=dict(grid_width=4,grid_height=4,collision_cells_raw=[0]*16))
        self.s=dict(save_id="steamcampaign02.sav",source={"session_id":"abc"},day=8,state_version=1,
                    furniture=[self.item],rooms=[room],cats=[])
        self.cfg=dict(planner=dict(rooms=[dict(id="A",role="breed",breeding=True,safe=True)]))

    def test_stock(self):
        self.assertEqual(player.special_options(self.s,self.cfg)[0]["action"]["subject_id"],"7")
        for change in (dict(locked=True),dict(special_effects=[]),dict(native_effect_multiplier=2),
                       dict(type_id="unverified")):
            self.assertFalse(player.special_options(dict(self.s,furniture=[self.item|change]),self.cfg))
        self.assertFalse(player.special_options(dict(self.s,furniture=[]),self.cfg))
        self.cfg["planner"]["rooms"][0]["role"]="manual"
        self.assertFalse(player.special_options(self.s,self.cfg))

    def sequence(self,mismatch):
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp)
            log=root/"log.json"
            calls=[]
            def reply(folder,state,req):
                calls.append(deepcopy(req))
                if not req["execute"]:return {"action":req["actions"][0]}
                self.assertEqual(req["player_preview_id"],calls[-2]["request_id"])
                self.assertEqual(req["furniture_context"]["preview_id"],req["player_preview_id"])
                after=deepcopy(state)
                after["state_version"]+=1
                after["furniture"][0].update(room_id=("B" if mismatch else "A") if len(calls)==2 else "",
                                             live_position_xy=[0,3])
                player.publish(root/"live-house.json",after)
                player.publish(root/"live-house-heartbeat.json",after)
                return dict(furniture_verified=True,published_state_version=after["state_version"])
            actions=[dict(kind=k,subject_id="7",room_id="A",xy=[0,3]) for k in ["PlaceFurniture","StoreFurniture"]]
            with patch.object(player,"send",reply):
                if mismatch:
                    with self.assertRaises(ValueError):player.execute(root,self.s,actions,None,log)
                    self.assertEqual(len(calls),2)
                    self.assertEqual(player.read(log)["completed"],0)
                else:
                    self.assertEqual(player.execute(root,self.s,actions,None,log)["completed"],2)
                    self.assertEqual([c["state_version"] for c in calls],[1,1,2,2])
                    self.assertEqual(len({c["request_id"] for c in calls}),4)

    def test_verified(self):self.sequence(False)
    def test_mismatch(self):self.sequence(True)


if __name__=="__main__":unittest.main()
