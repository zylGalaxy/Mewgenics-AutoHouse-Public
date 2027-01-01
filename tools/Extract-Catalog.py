"""Extract local game data resources from a validated GPAK index; never writes to the game."""
import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import struct

def extract_catalog(archive: Path, destination: Path):
    if destination.exists():
        raise ValueError("Choose a new output directory; existing catalog exports are preserved")
    records = []
    archive_size = archive.stat().st_size
    with archive.open("rb") as stream:
        def read(fmt):
            size = struct.calcsize(fmt)
            data = stream.read(size)
            if len(data) != size:
                raise ValueError("Truncated GPAK index")
            return struct.unpack(fmt, data)[0]
        count = read("<I")
        if count > 1_000_000:
            raise ValueError("Invalid GPAK resource count")
        names = set()
        for _ in range(count):
            length = read("<H")
            name = stream.read(length).decode("utf-8", errors="strict")
            path = PurePosixPath(name)
            if not length or path.is_absolute() or ".." in path.parts or "\\" in name or ":" in name or name in names:
                raise ValueError("Unsafe or duplicate GPAK resource path")
            names.add(name)
            records.append({"path": name, "size_bytes": read("<I")})
        data_start = stream.tell()
        if data_start + sum(entry["size_bytes"] for entry in records) != archive_size:
            raise ValueError("GPAK index does not account for the complete archive")
        index_hash = hashlib.sha256()
        stream.seek(0)
        index_hash.update(stream.read(data_start))
        offset = data_start
        extracted = []
        for entry in records:
            name = entry["path"]
            selected = name.startswith("data/") and (name.endswith(".gon") or name.endswith(".csv")
                                                        or name == "data/furniture_info.data")
            if selected:
                stream.seek(offset)
                data = stream.read(entry["size_bytes"])
                if len(data) != entry["size_bytes"]:
                    raise ValueError("Truncated GPAK data")
                output = destination / name
                output.parent.mkdir(parents=True, exist_ok=True)
                output.write_bytes(data)
                extracted.append({**entry, "sha256": hashlib.sha256(data).hexdigest()})
            offset += entry["size_bytes"]
    report = {"schema_version": 1, "source_archive": str(archive.resolve()), "archive_size_bytes": archive_size,
        "index_sha256": index_hash.hexdigest(), "resource_count": count, "extracted_count": len(extracted),
        "resources": extracted, "semantic_catalog_complete": False,
        "note": "Local raw game definitions and localization. Inheritance and runtime effects are not evaluated."}
    destination.mkdir(parents=True, exist_ok=True)
    (destination / "manifest.json").write_text(json.dumps(report, ensure_ascii=False, indent=2)+"\n", encoding="utf-8")
    return report

if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--archive", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    report = extract_catalog(args.archive, args.output)
    print(f"Catalog resources extracted: {report['extracted_count']} / {report['resource_count']}; semantic catalog pending.")
