"""Inspect the 1.11 Factions entry requirement and local free-map assets.

At eboot 0x3b4543, the entry gate reads DC entry 0x835e1915 and checks each
inventory entitlement via 0x6ef60. Inventory labels are in entry 0xd2a75673;
the update's player-inventory.bin maps requirement 7 to THELASTOFUSDLC04.
This inspection does not install content or modify the game's entitlement checks.
"""
import struct
import lzma
import zlib
from pathlib import Path

from tlou_net_config import Dc, psarc_read


def required_labels(update):
    data = psarc_read(Path(update) / "patch.psarc",
                      "build/ps4/main/bin/dc1/player-inventory.bin")
    dc = Dc(data)

    def rows(entry):
        header = dc.entries[entry]
        count = struct.unpack_from("<I", data, header)[0]
        start = dc.q(header + 8)
        if count > 64 or start + count * 16 > dc.size:
            raise ValueError("Invalid Factions entitlement table")
        return range(start, start + count * 16, 16)

    def string(at):
        pointer = dc.q(at)
        if not 0 < pointer < dc.size:
            raise ValueError("Invalid entitlement string pointer")
        return data[pointer:data.index(b"\0", pointer, dc.size)].decode("ascii")

    inventory = {struct.unpack_from("<I", data, row + 8)[0]: string(row)
                 for row in rows(0xd2a75673)}
    labels = []
    for row in rows(0x835e1915):
        index = struct.unpack_from("<I", data, row)[0]
        label = string(row + 8)
        if not 1 <= len(label) <= 16 or inventory.get(index) != label + ".edat":
            raise ValueError("Factions requirement and inventory label disagree")
        labels.append(label)
    if not labels:
        raise ValueError("No Factions free-map requirement found")
    return labels


def inspect_content(game, update):
    labels = required_labels(update)
    # The shipped net module's beach-9b and plaza-9 level records name these packages.
    packages = ("coop-sewer-camp", "coop-hun-plaza")
    required = [f"pak32/{name}-{kind}.pak" for name in packages
                for kind in ("ingame14", "tstrm")]
    found = {name: [] for name in required}
    unreadable = []
    archives = sorted(set(Path(game).rglob("*.psarc")) | set(Path(update).rglob("*.psarc")))
    for archive in archives:
        try:
            names = psarc_read(archive)
        except (OSError, ValueError, struct.error, zlib.error, lzma.LZMAError, SystemExit):
            unreadable.append(str(archive))
            continue
        names = {name.removeprefix("/").removeprefix("build/ps4/main/") for name in names}
        for name in required:
            if name in names:
                found[name].append(str(archive))
    # Loose files can override archive entries, just as the runtime's update overlay does.
    for root in (Path(game), Path(update)):
        for name in required:
            path = root / "build/ps4/main" / name
            if path.is_file() and path.stat().st_size:
                found[name].append(str(path))
    return {"required_labels": labels, "archives_inspected": len(archives),
            "map_package_entries": found, "missing_map_entries": [n for n in required if not found[n]],
            "unreadable_archives": unreadable,
            "mode": "network-only; entitlement simulated, no map content installed"}
# Stragglers Online changes on 2026-11-16. See CHANGES.md.
