"""Inventory and configure bundled Factions add-ons in a generated local net module.

The source game archives, item IDs, prices, skill rules and profile are untouched.
Only the primary product pointer of each explicitly catalogued multiplayer item
is redirected to the local AppContent label. See docs/CLIENT-063-DLC.md.
"""

import argparse
import hashlib
import json
import re
import struct
from pathlib import Path

from tlou_net_config import Dc, MODULE_IN_UPDATE, psarc_read


STOCK_MODULE_SHA256 = "ede1e486d760867c83a94a90af0c23d10e685d8a16c40a7966376871127b31b2"
CATALOG_ENTRY = 0x9186FDEC
PRODUCT_FILENAME = re.compile(rb"([A-Z0-9]{16})\.edat\x00")
LOCAL_LABEL = "STRAGGLERSDLC001"
CATALOG_PATH = Path(__file__).with_name("factions_dlc_catalog.json")
ITEM_CATEGORIES = frozenset(("cosmetic_headgear", "weapon", "free_weapon",
                             "survival_skill", "cosmetic_gesture", "execution_animation"))
# Exclude all eleven administrative/map/promotion rows and all five bundle-only
# aliases. Individual bundle cosmetics retain their own rows. Never derive this
# selection from presentation order in an inventory report.
ITEM_ROWS = frozenset(range(11, 69)) | frozenset(range(74, 149))


def configure_bundled_dlc(data):
    """Return (generated module, diagnostic report); unknown stock data stays intact.

    Must run BEFORE other net-module transformations. The digest pins all offsets
    and records, including excluded rows. This never searches/replaces arbitrary
    product strings or changes an inventory ID.
    """
    digest = hashlib.sha256(data).hexdigest()
    if digest != STOCK_MODULE_SHA256:
        return bytes(data), {"status": "unsupported", "module_sha256": digest,
                             "enabled_count": 0,
                             "reason": "Unrecognized stock net module; DLC configuration left unchanged."}
    try:
        catalog = json.loads(CATALOG_PATH.read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        raise ValueError('Bundled DLC catalog is missing or damaged; extract the complete client ZIP again.') from exc
    items = catalog["items"]
    excluded = catalog['excluded']
    if (catalog["module_sha256"] != digest or len(items) != 133
            or {item['row_index'] for item in items} != ITEM_ROWS):
        raise ValueError("Bundled DLC catalog does not match this build")
    if (len(excluded) != 16 or {item['row_index'] for item in excluded}
            != set(range(149)) - ITEM_ROWS):
        raise ValueError('Bundled DLC exclusions do not match this build')
    records = _catalog_records(data)
    dc = Dc(data)
    start = dc.q(dc.entries[CATALOG_ENTRY] + 8)
    seen = set()
    positions = []
    for item in items + excluded:
        index = item["row_index"]
        if (not isinstance(index, int) or not 0 <= index < len(records) or index in seen
                or (index in ITEM_ROWS and item["category"] not in ITEM_CATEGORIES)):
            raise ValueError("Invalid bundled DLC catalog row")
        seen.add(index)
        position = start + index * 56
        inventory_id = struct.unpack_from("<I", data, position + 32)[0]
        if (records[index]["primary"] != item["primary"]
                or inventory_id != item["inventory_id"] or not 0 <= inventory_id <= 167):
            raise ValueError("Bundled DLC catalog identity mismatch")
        if index in ITEM_ROWS:
            positions.append(position)
    # Append one local label; preserve every stock string and all other fields.
    target = (dc.size + 7) & ~7
    body = bytearray(data[:dc.size].ljust(target, b"\0"))
    body += (LOCAL_LABEL + ".edat\0").encode("ascii")
    size = (len(body) + 7) & ~7
    body += bytes(size - len(body))
    struct.pack_into("<I", body, 8, size)
    for position in positions:
        struct.pack_into("<Q", body, position, target)
    bitmap = dc.bitmap + bytes(max(0, (size + 63) // 64 - len(dc.bitmap)))
    result = bytes(body) + struct.pack("<I", len(bitmap)) + bitmap
    counts = {category: sum(item["category"] == category for item in items)
              for category in sorted(ITEM_CATEGORIES)}
    report = {"status": "configured", "module_sha256": digest, "enabled_count": len(items),
              "categories": counts, "local_label": LOCAL_LABEL,
              "excluded_count": len(records) - len(items),
              "validation": "Catalog mapping only; in-game assets and mixed-client behavior need acceptance testing."}
    return result, report


def _catalog_records(data):
    dc = Dc(data)
    header = dc.entries.get(CATALOG_ENTRY)
    if header is None or header + 16 > dc.size or not dc.is_pointer(header + 8):
        raise ValueError("Missing retail catalog in the net module")
    count = dc.q(header)
    start = dc.q(header + 8)
    record_size = 56
    if not 0 < count <= 1024 or not 0 < start <= dc.size - record_size * count:
        raise ValueError("Invalid retail catalog extent")

    records = []
    for row in range(start, start + record_size * count, record_size):
        products = []
        for column in (0, 8, 16, 24):
            position = row + column
            offset = dc.q(position)
            if column and not offset and not dc.is_pointer(position):
                continue
            if not dc.is_pointer(position) or not 0 < offset < dc.size:
                raise ValueError("Invalid retail product reference")
            match = PRODUCT_FILENAME.match(data, offset, dc.size)
            if not match:
                raise ValueError("Unexpected retail product filename")
            products.append(match[1].decode("ascii"))
        records.append({"primary": products[0], "other_products_on_record": products[1:]})
    return records


def inspect_catalog(update):
    """Return retail references only. The table does not establish asset availability or ownership."""
    update = Path(update)
    if (update / "uroot").is_dir():
        update = update / "uroot"
    data = psarc_read(update / "patch.psarc", MODULE_IN_UPDATE)
    digest = hashlib.sha256(data).hexdigest()
    if digest != STOCK_MODULE_SHA256:
        raise ValueError("Unrecognized net module. Expected the stock CUSA00552 update 1.11.")
    records = _catalog_records(data)
    return {"module_sha256": digest, "record_count": len(records), "records": records}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("update", type=Path, help="Local update folder containing uroot or patch.psarc")
    args = parser.parse_args()
    try:
        result = inspect_catalog(args.update)
    except (OSError, ValueError, struct.error) as exc:
        parser.exit(1, f"Catalog inspection failed: {exc}\n")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
# Stragglers Online changes on 2026-11-22. See CHANGES.md.
