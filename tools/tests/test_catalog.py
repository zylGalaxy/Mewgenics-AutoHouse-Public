import importlib.util
from pathlib import Path
import struct
import tempfile
import unittest

spec = importlib.util.spec_from_file_location("catalog", Path(__file__).parents[1] / "Extract-Catalog.py")
catalog = importlib.util.module_from_spec(spec)
spec.loader.exec_module(catalog)

class CatalogTests(unittest.TestCase):
    def test_index_extraction_and_resource_selection(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            entries = [("data/house.gon", b"rooms {}"), ("data/furniture_info.data", b"geometry"),
                       ("audio/test.wav", b"not exported")]
            data = struct.pack("<I", len(entries))
            for name, content in entries:
                encoded = name.encode()
                data += struct.pack("<H",len(encoded))+encoded+struct.pack("<I",len(content))
            data += b"".join(content for _,content in entries)
            archive = root / "test.gpak"
            archive.write_bytes(data)
            report = catalog.extract_catalog(archive, root / "output")
            self.assertEqual(report["extracted_count"], 2)
            self.assertEqual((root / "output/data/house.gon").read_bytes(), b"rooms {}")
            self.assertFalse((root / "output/audio/test.wav").exists())
            self.assertEqual(archive.read_bytes(), data)

    def test_invalid_length_and_traversal_rejected_before_output(self):
        for name, length in [("../data/test.gon", 0), ("data/test.gon", 99)]:
            with self.subTest(name=name), tempfile.TemporaryDirectory() as folder:
                root = Path(folder)
                encoded = name.encode()
                archive = root / "test.gpak"
                archive.write_bytes(struct.pack("<IH",1,len(encoded))+encoded+struct.pack("<I",length))
                with self.assertRaises(ValueError):
                    catalog.extract_catalog(archive, root / "output")
                self.assertFalse((root / "output").exists())

if __name__ == "__main__":
    unittest.main(verbosity=2)
