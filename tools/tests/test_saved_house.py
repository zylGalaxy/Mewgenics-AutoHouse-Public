"""Exercise the C++ exporter with independent SQLite/binary fixtures; no real saves."""
import argparse
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import sqlite3
import struct
import subprocess
import tempfile
import unittest

parser = argparse.ArgumentParser()
parser.add_argument("--exporter", required=True)
options, remaining = parser.parse_known_args()
EXPORTER = options.exporter

@contextmanager
def fixture_database(path):
    db = sqlite3.connect(path)
    try:
        with db:
            yield db
    finally:
        db.close()

def text(value):
    data = value.encode("ascii")
    return struct.pack("<Q", len(data)) + data

def cat_blob(version=19, fertility=1.2, presentation=1, birth=90):
    name = "团子🐈".encode("utf-16-le")
    raw = struct.pack("<IQQ", version, 0xFEFEFEFEFEFEFEFE, len(name) // 2) + name
    raw += text("") + struct.pack("<IIQ", 1, presentation, 1) + text("None")
    appearance = bytearray(368)
    struct.pack_into("<Iddqd dqd d".replace(' ', ''), appearance, 0,
                     3, .4, .8, -1, .25, .6, 123, .5, fertility)
    struct.pack_into("<I", appearance, 68, 42)
    for i in range(14):
        struct.pack_into("<I", appearance, 80 + i * 20, 100 + i)
    raw += appearance + text("female1") + struct.pack("<d", 0.5)
    raw += struct.pack("<21i", *([7] * 7 + [0] * 14)) + text("none") + bytes(14)
    for value in ["DefaultMove", "BasicMelee", "TestSkill"] + ["None"] * 7:
        raw += text(value)
    for value in ["PassiveA", "None", "DisorderA", "None"]:
        raw += text(value) + struct.pack("<I", 1)
    suffix = bytearray(115)
    struct.pack_into("<I", suffix, 0, 3)
    struct.pack_into("<qqQ", suffix, 12, birth, -1, 0)
    raw += text("Colorless") + suffix
    # Literal-only LZ4 block, independently generated from the block format.
    extension = len(raw) - 15
    encoded = bytearray([0xF0])
    while extension >= 255:
        encoded.append(255)
        extension -= 255
    encoded.append(extension)
    return struct.pack("<I", len(raw)) + encoded + raw

def house(keys=(42,)):
    data = struct.pack("<II", 0, len(keys))
    for key in keys:
        data += struct.pack("<Q", key) + text("RoomA") + struct.pack("<ddd", 1.25, 2, 3)
    return data


def saved_table(rows, width, capacity=None):
    # Independent producer with synthetic slot controls and a version marker.
    capacity = max(1, len(rows) + 2) if capacity is None else capacity
    if len(rows) > capacity:
        raise ValueError('fixture capacity too small')
    controls = bytes(i % 128 for i in range(len(rows))) + bytes([128]) * (capacity - len(rows))
    controls += b'\xff' + bytes(16)
    payload = b''.join(rows) + bytes((capacity - len(rows)) * width)
    return struct.pack('<QQQ', 0xfffffffffffffff5, len(rows), capacity) + controls + payload + bytes(8)


def pedigree_blob(nodes=((42, 10, -1, .25), (10, -1, -1, 0.)),
                  pairs=((42, 42, .625), (-1, 42, 0.)), members=(42,)):
    return (saved_table([struct.pack('<qqqd', *r) for r in nodes], 32)
            + saved_table([struct.pack('<qqd', *r) for r in pairs], 24)
            + saved_table([struct.pack('<q', r) for r in members], 8))

class SavedHouseTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="autohouse_中文_")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.save = self.root / "测试.sav"
        self.output = self.root / "快照.json"
        with fixture_database(self.save) as db:
            db.executescript("CREATE TABLE cats(key INTEGER PRIMARY KEY,data BLOB) STRICT;"
                "CREATE TABLE files(key TEXT PRIMARY KEY,data BLOB) STRICT;"
                "CREATE TABLE furniture(key INTEGER PRIMARY KEY,data BLOB) STRICT;"
                "CREATE TABLE properties(key TEXT PRIMARY KEY,data ANY) STRICT;")
            db.executemany("INSERT INTO properties VALUES (?,?)", [("current_day", 100), ("version_string", "1.1")])
            db.execute("INSERT INTO files VALUES ('house_state',?)", (house(),))
            db.execute("INSERT INTO cats VALUES (42,?)", (cat_blob(),))
            furniture = struct.pack("<I", 1) + text("test_furniture") + struct.pack("<Q", 0)
            furniture += text("RoomA") + struct.pack("<iiIII", -1, 2, 0, 1, 1)
            db.execute("INSERT INTO furniture VALUES (1,?)", (furniture,))

    def run_export(self, expect_success=True, extra_args=()):
        before = self.save.read_bytes()
        files_before = {p.name for p in self.root.iterdir()}
        result = subprocess.run([EXPORTER, "--save-file", str(self.save), "--output", str(self.output), *extra_args],
            capture_output=True, timeout=15)
        self.assertEqual(self.save.read_bytes(), before, "Exporter modified the source save")
        self.assertEqual(result.returncode == 0, expect_success, result.stderr.decode("utf-8", errors="replace"))
        self.assertEqual({p.name for p in self.root.iterdir()} - files_before,
            {self.output.name} if expect_success else set(), "Unexpected sidecar or partial output")
        return json.loads(self.output.read_text(encoding="utf-8")) if expect_success else None

    def test_founders_predate_day_zero(self):
        for birth in (-2, -1, 0, -3, 1):
            with self.subTest(birth=birth):
                with fixture_database(self.save) as db:
                    db.execute("UPDATE properties SET data=0 WHERE key='current_day'")
                    db.execute("UPDATE cats SET data=?", (cat_blob(birth=birth),))
                valid = -2 <= birth <= 0
                result = self.run_export(expect_success=valid)
                if valid:
                    self.assertEqual(result["cats"][0]["lifecycle"]["birth_day"], birth)
                    self.assertEqual(result["cats"][0]["lifecycle"]["age_days"], -birth)
                    self.output.unlink()

    def test_valid_utf8_snapshot_and_large_ids(self):
        report = self.run_export()
        cat = report["cats"][0]
        self.assertEqual(cat["name"], "团子🐈")
        self.assertEqual(cat["native_id64"], str(0xFEFEFEFEFEFEFEFE))
        self.assertEqual(cat["lifecycle"]["age_days"], 10)
        self.assertEqual(len(cat["physical_parts"]), 15)
        self.assertEqual(cat["active_skill_slots"][0], "TestSkill")
        self.assertEqual(cat["personality"], {"code_raw": 3, "libido_raw": .4, "sexuality_raw": .8, "fertility_raw": 1.2})
        self.assertEqual(cat["relationships"]["lover_id_raw"], '-1')
        self.assertEqual(cat["relationships"]["enemy_id_raw"], '123')
        self.assertEqual(report["rooms"][0]["resident_count"], 1)
        self.assertEqual(len(report["furniture"]), 1)
        self.assertFalse(report["planning_ready"])
        self.assertIsNone(cat["parents"])
        self.assertEqual(report["source"]["sha256"], hashlib.sha256(self.save.read_bytes()).hexdigest())

    def test_zero_fertility_and_independent_sex_presentation(self):
        with fixture_database(self.save) as db:
            db.execute("UPDATE cats SET data=?", (cat_blob(fertility=0, presentation=2),))
        cat = self.run_export()["cats"][0]
        self.assertEqual(cat["personality"]["fertility_raw"], 0)
        self.assertEqual(cat["sex_code"], 1)
        self.assertEqual(cat["sex_presentation_code"], 2)

    def test_nonfinite_social_scalar_rejected(self):
        with fixture_database(self.save) as db:
            db.execute("UPDATE cats SET data=?", (cat_blob(fertility=float('nan')),))
        self.run_export(False)

    def test_duplicate_resident_rejected(self):
        with fixture_database(self.save) as db:
            db.execute("UPDATE files SET data=?", (house((42,42)),))
        self.run_export(False)

    def test_missing_cat_rejected(self):
        with fixture_database(self.save) as db:
            db.execute("DELETE FROM cats")
        self.run_export(False)

    def test_unknown_format_rejected(self):
        with fixture_database(self.save) as db:
            db.execute("UPDATE cats SET data=?", (cat_blob(20),))
        self.run_export(False)

    def test_truncated_compression_rejected(self):
        with fixture_database(self.save) as db:
            db.execute("UPDATE cats SET data=?", (cat_blob()[:-20],))
        self.run_export(False)

    def test_trailing_house_bytes_rejected(self):
        with fixture_database(self.save) as db:
            db.execute("UPDATE files SET data=?", (house()+b"unknown",))
        self.run_export(False)

    def test_wal_source_rejected(self):
        (self.root / (self.save.name + "-wal")).write_bytes(b"active")
        self.run_export(False)

    def test_hard_link_cannot_overwrite_source(self):
        os.link(self.save, self.output)
        self.run_export(False)

    def test_beta_container_keeps_strict_record_and_unknown_version_gates(self):
        with fixture_database(self.save) as db:
            db.execute("UPDATE properties SET data='1.2beta' WHERE key='version_string'")
        result = self.run_export()
        self.assertEqual(result['properties']['version_string'], '1.2beta')
        self.assertEqual(result['cats'][0]['format_version'], 19)
        self.assertFalse(result['complete'])
        self.assertFalse(result['planning_ready'])
        self.assertNotIn('game_build_id', result)
        with fixture_database(self.save) as db:
            db.execute("UPDATE cats SET data=? WHERE key=42", (cat_blob(version=20),))
        self.run_export(False)
        with fixture_database(self.save) as db:
            db.execute("UPDATE cats SET data=? WHERE key=42", (cat_blob(),))
            db.execute("UPDATE properties SET data='future-unknown' WHERE key='version_string'")
        self.run_export(False)

    def catalog_fixture(self):
        path = self.root / '静态目录.json'
        name = {'key': 'N', 'en': 'English', 'zh-cn': '中文'}
        entry = {'id': 'TestSkill', 'name': name, 'description': name, 'source': 'data/test.gon'}
        path.write_text(json.dumps({'schema_version': 1, 'catalog_version': 'test:1', 'game_build_id': 'test',
                                   'categories': {'abilities': {'TestSkill': entry}}}), encoding='utf-8')
        return path

    def test_static_catalog_annotation_preserves_partial_state(self):
        path = self.catalog_fixture()
        before = path.read_bytes()
        report = self.run_export(extra_args=('--catalog', str(path)))
        self.assertEqual(report['cats'][0]['catalog']['active_skill_slots'][0]['name']['zh-cn'], '中文')
        self.assertIsNone(report['cats'][0]['effective_stats'])
        self.assertIsNone(report['cats'][0]['parents'])
        self.assertFalse(report['complete'])
        self.assertFalse(report['planning_ready'])
        self.assertFalse(report['catalog_annotation']['save_build_verified'])
        self.assertEqual(path.read_bytes(), before)

    def test_offline_import_preserves_partial_status_and_rejects_duplicate_ids(self):
        report = self.run_export()
        result = subprocess.run([EXPORTER, '--inspect', str(self.output)], capture_output=True, text=True, encoding='utf-8')
        self.assertEqual(result.returncode, 0, result.stderr)
        summary = json.loads(result.stdout)
        self.assertFalse(summary['complete'])
        self.assertEqual(summary['imported_as'], 'offline_observation')
        report['cats'].append(report['cats'][0].copy())
        self.output.write_text(json.dumps(report), encoding='utf-8')
        result = subprocess.run([EXPORTER, '--inspect', str(self.output)], capture_output=True, text=True, encoding='utf-8')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('duplicate', result.stderr)

    def test_catalog_source_and_hardlink_cannot_be_overwritten(self):
        path = self.catalog_fixture()
        before = path.read_bytes()
        os.link(path, self.output)
        self.run_export(False, ('--catalog', str(path)))
        self.assertEqual(path.read_bytes(), before)

    def test_invalid_catalog_does_not_write_snapshot(self):
        path = self.root / 'invalid.json'
        path.write_text('{}', encoding='utf-8')
        self.run_export(False, ('--catalog', str(path)))

    def put_pedigree(self, blob):
        with fixture_database(self.save) as db:
            db.execute("INSERT OR REPLACE INTO files VALUES ('pedigree',?)", (blob,))

    def test_saved_pedigree_links_historical_nodes_and_preserves_opaque_values(self):
        self.put_pedigree(pedigree_blob())
        result = self.run_export()
        self.assertEqual([r['id'] for r in result['pedigree']], ['10', '42'])
        parents = result['cats'][0]['parents']
        self.assertEqual(parents, {'parent_a': '10', 'parent_b': None, 'source': 'files.pedigree'})
        self.assertEqual(result['resident_cat_count'], 1, 'Historical ancestors are not residents')
        self.assertEqual(result['pedigree'][1]['parent_b_id_raw'], '-1')
        self.assertEqual(result['pedigree'][1]['stored_coefficient_raw'], .25)
        self.assertFalse(result['pedigree'][0]['confirmed_founder'])
        self.assertNotIn('own_coi', result['pedigree'][1])
        self.assertEqual(result['pedigree_metadata']['nonpositive_pair_id_count'], 1)
        self.assertEqual(result['pedigree_metadata']['resident_records_matched'], 1)
        self.assertFalse(result['pedigree_metadata']['coefficient_semantics_verified'])
        self.assertIn('pedigree_coefficient_semantics', result['missing_fields'])
        self.assertFalse(result['complete'])
        self.assertFalse(result['planning_ready'])

    def test_missing_pedigree_remains_unknown(self):
        result = self.run_export()
        self.assertIsNone(result['pedigree'])
        self.assertIsNone(result['cats'][0]['parents'])
        self.assertFalse(result['pedigree_metadata']['available'])
        self.assertIn('pedigree', result['missing_fields'])

    def test_empty_pedigree_does_not_invent_resident_parents(self):
        self.put_pedigree(pedigree_blob((), (), ()))
        result = self.run_export()
        self.assertEqual(result['pedigree'], [])
        self.assertIsNone(result['cats'][0]['parents'])
        self.assertIn('resident_parentage', result['missing_fields'])

    def test_pedigree_large_ids_and_external_ancestors_remain_exact(self):
        large = 9007199254740993
        self.put_pedigree(pedigree_blob(((42, large, -1, .1),), (), (large,)))
        result = self.run_export()
        self.assertEqual(result['cats'][0]['parents']['parent_a'], str(large))
        self.assertEqual(result['pedigree_metadata']['unresolved_parent_ids'], [str(large)])
        self.assertEqual(result['pedigree_membership_ids_raw'], [str(large)])

    def test_pedigree_unknown_marker_counts_and_lengths_rejected(self):
        original = pedigree_blob()
        mutations = [original[:-1], original + b'trailing']
        for offset, value in ((0, 0xfffffffffffffff6), (8, 3), (16, 1000001)):
            changed = bytearray(original)
            struct.pack_into('<Q', changed, offset, value)
            mutations.append(changed)
        changed = bytearray(original)
        changed[24 + 4] = 128  # first table capacity=4; corrupt the sentinel
        mutations.append(changed)
        for offset in (len(saved_table([bytes(32), bytes(32)], 32)),
                       len(saved_table([bytes(32), bytes(32)], 32)) + len(saved_table([bytes(24), bytes(24)], 24))):
            changed = bytearray(original)
            struct.pack_into('<Q', changed, offset, 0)
            mutations.append(changed)
        for blob in mutations:
            with self.subTest(blob_length=len(blob)):
                self.put_pedigree(blob)
                self.run_export(False)

    def test_pedigree_duplicate_self_parent_cycles_and_nonfinite_rejected(self):
        bad_nodes = [((42, -1, -1, 0.), (42, 10, -1, 0.)),
                     ((42, 42, -1, 0.),), ((42, 10, -1, 0.), (10, 42, -1, 0.)),
                     ((42, -1, -1, float('nan')),), ((42, -1, -1, float('inf')),)]
        for nodes in bad_nodes:
            with self.subTest(nodes=nodes):
                self.put_pedigree(pedigree_blob(nodes))
                self.run_export(False)

    def test_pedigree_duplicate_pairs_and_members_rejected(self):
        for blob in (pedigree_blob(pairs=((42, 10, 0.), (42, 10, .1))),
                     pedigree_blob(pairs=((42, 10, float('nan')),)),
                     pedigree_blob(members=(42, 42))):
            self.put_pedigree(blob)
            self.run_export(False)

    def test_saved_pedigree_can_be_annotated_with_static_catalog(self):
        self.put_pedigree(pedigree_blob())
        path = self.catalog_fixture()
        result = self.run_export(extra_args=('--catalog', str(path)))
        self.assertEqual(result['cats'][0]['parents']['parent_a'], '10')
        self.assertEqual(len(result['pedigree']), 2)
        self.assertFalse(result['catalog_annotation']['save_build_verified'])

    def test_deep_saved_ancestry_does_not_use_recursive_traversal(self):
        nodes = [(i, i - 1 if i > 1 else -1, -1, 0.) for i in range(1, 2049)]
        self.put_pedigree(pedigree_blob(nodes, (), ()))
        result = self.run_export()
        self.assertEqual(len(result['pedigree']), 2048)
        self.assertEqual(result['cats'][0]['parents']['parent_a'], '41')

    def test_opaque_coefficients_and_nonpositive_ids_are_not_reclassified(self):
        self.put_pedigree(pedigree_blob(((42, -2, 0, -1.),), ((-2, 42, 2.),), (-2,)))
        result = self.run_export()
        node = result['pedigree'][0]
        self.assertIsNone(node['parent_a'])
        self.assertEqual(node['parent_a_id_raw'], '-2')
        self.assertEqual(node['stored_coefficient_raw'], -1.)
        self.assertEqual(result['pedigree_pair_coefficients_raw'][0]['stored_coefficient_raw'], 2.)
        self.assertFalse(node['confirmed_founder'])

if __name__ == "__main__":
    unittest.main(argv=[__file__, *remaining], verbosity=2)
