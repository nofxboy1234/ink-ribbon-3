#!/usr/bin/env python3
"""
Build Standard (Classic) Care Center item atlas and C data tables.

Reads Evil Resource Standard (Classic) (gm95) room & item data, downloads
authentic Resident Evil Requiem item icon PNGs, removes outer pure-black
background via border flood-fill, packs a single RGBA atlas at
assets/icons/items_atlas.png, places every collectible item inside its
walkable room polygon on data/care_center.irmap, and emits src/items_data.h.
"""

import collections
import io
import json
import math
import os
import re
import sys
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import irmap_format  # noqa: E402

ER_SRC = "/tmp/er_gm95_rooms.json"
REPO_SRC = os.path.join(ROOT, "tools", "items_gm95_source.json")
ICON_CACHE = "/tmp/er_icons"
ATLAS_PATH = os.path.join(ROOT, "assets", "icons", "items_atlas.png")
HEADER_PATH = os.path.join(ROOT, "src", "items_data.h")
MAP_PATH = os.path.join(ROOT, "data", "care_center.irmap")
AUDIT_DIR = os.path.join(ROOT, "build", "audit")

FLOOR_MAP = {
    "re9_carecenterbasement_map": 0,
    "re9_carecenter1f_map": 1,
    "re9_carecenter2f_map": 2,
    "re9_carecenter3f_map": 3,
}
FLOOR_NAMES = {0: "B", 1: "1F", 2: "2F", 3: "3F"}

# Non-collectible world fixtures / enemies / characters to skip
SKIP_SLUGS = {
    "wooden-crate",
    "large-vase",
    "red-explosive-canister",
    "typewriter",
    "item-box",
    "supply-box",
    "mr-raccoon-memoriam",
}

# Item categories (matching IrItemCategory enum in src/items.h)
CAT_RECOVERY = "IR_ITEM_CAT_RECOVERY"
CAT_WEAPON = "IR_ITEM_CAT_WEAPON"
CAT_AMMO = "IR_ITEM_CAT_AMMO"
CAT_CRAFTING = "IR_ITEM_CAT_CRAFTING"
CAT_KEY = "IR_ITEM_CAT_KEY"
CAT_CHARM = "IR_ITEM_CAT_CHARM"
CAT_UPGRADE = "IR_ITEM_CAT_UPGRADE"
CAT_MISC = "IR_ITEM_CAT_MISC"

# Action flags (bitmask matching src/items.h)
ACT_USE = "IR_ITEM_ACT_USE"
ACT_EQUIP = "IR_ITEM_ACT_EQUIP"
ACT_COMBINE = "IR_ITEM_ACT_COMBINE"
ACT_EXAMINE = "IR_ITEM_ACT_EXAMINE"
ACT_DISCARD = "IR_ITEM_ACT_DISCARD"

# Authentic Resident Evil Requiem item metadata keyed by icon slug
ITEM_META = {
    # Recovery
    "green-herb": (
        "Green Herb", CAT_RECOVERY, 1, 35, 0,
        f"{ACT_USE} | {ACT_COMBINE} | {ACT_EXAMINE} | {ACT_DISCARD}",
        "A medicinal herb native to the Arklay region. Restores a small amount of health, or combine with another Green Herb or Infected Blood.",
    ),
    "mixed-herb-gg": (
        "Mixed Herb (G+G)", CAT_RECOVERY, 1, 70, 0,
        f"{ACT_USE} | {ACT_COMBINE} | {ACT_EXAMINE} | {ACT_DISCARD}",
        "Two blended Green Herbs with enhanced restorative potency. Combine with a third Green Herb for full recovery.",
    ),
    "mixed-herb-ggg": (
        "Mixed Herb (G+G+G)", CAT_RECOVERY, 1, 100, 0,
        f"{ACT_USE} | {ACT_EXAMINE} | {ACT_DISCARD}",
        "A potent triple-herb blend. Fully restores Grace's health.",
    ),
    "med-injector": (
        "Med Injector", CAT_RECOVERY, 3, 100, 0,
        f"{ACT_USE} | {ACT_EXAMINE} | {ACT_DISCARD}",
        "Auto-injector loaded with emergency coagulant and tissue restorative. Fully restores health on use.",
    ),
    "stabilizer": (
        "Stabilizer", CAT_UPGRADE, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Neuro-stabilizer compound used at Rhodes Hill. Permanently improves weapon handling and aim stability.",
    ),
    "steroids": (
        "Steroids", CAT_UPGRADE, 1, 100, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Experimental steroid vial. Permanently increases maximum health and fully restores current health.",
    ),
    # Weapons
    "b934": (
        "B934", CAT_WEAPON, 1, 0, 12,
        f"{ACT_EQUIP} | {ACT_COMBINE} | {ACT_EXAMINE} | {ACT_DISCARD}",
        "Compact 9mm semi-automatic handgun. Reliable sidearm with steady handling; uses Handgun Ammo.",
    ),
    "classic-70": (
        "Classic 70", CAT_WEAPON, 1, 0, 5,
        f"{ACT_EQUIP} | {ACT_COMBINE} | {ACT_EXAMINE} | {ACT_DISCARD}",
        "Vintage bolt-action hunting rifle with high precision and stopping power.",
    ),
    "s-and-s-m232": (
        "S&S M232", CAT_WEAPON, 1, 0, 10,
        f"{ACT_EQUIP} | {ACT_COMBINE} | {ACT_EXAMINE} | {ACT_DISCARD}",
        "High-precision 9mm tactical pistol recovered from the Care Center; uses Handgun Ammo.",
    ),
    "requiem": (
        "Requiem", CAT_WEAPON, 1, 0, 5,
        f"{ACT_EQUIP} | {ACT_COMBINE} | {ACT_EXAMINE}",
        "Heavy-bore 12.7x55mm assault revolver capable of staggering armored foes.",
    ),
    "msbg-500": (
        "MSBG 500", CAT_WEAPON, 1, 0, 6,
        f"{ACT_EQUIP} | {ACT_COMBINE} | {ACT_EXAMINE} | {ACT_DISCARD}",
        "Pump-action 12-gauge combat shotgun. Devastating at close range; uses Shotgun Shells.",
    ),
    "hunting-knife": (
        "Hunting Knife", CAT_WEAPON, 1, 0, 0,
        f"{ACT_EQUIP} | {ACT_EXAMINE} | {ACT_DISCARD}",
        "Heavy full-tang hunting knife. Useful for breaking crates and self-defense counterattacks.",
    ),
    "makeshift-knife": (
        "Makeshift Knife", CAT_WEAPON, 1, 0, 0,
        f"{ACT_EQUIP} | {ACT_EXAMINE} | {ACT_DISCARD}",
        "Improvised blade cobbled together by Care Center staff. Fragile but effective in an emergency.",
    ),
    "hand-grenade": (
        "Hand Grenade", CAT_WEAPON, 3, 0, 0,
        f"{ACT_EQUIP} | {ACT_USE} | {ACT_EXAMINE} | {ACT_DISCARD}",
        "Fragmentation grenade that clears tight corridors and knocks down groups of infected.",
    ),
    "molotov-cocktail": (
        "Molotov Cocktail", CAT_WEAPON, 3, 0, 0,
        f"{ACT_EQUIP} | {ACT_USE} | {ACT_EXAMINE} | {ACT_DISCARD}",
        "Incendiary bottle crafted from volatile infected blood. Engulfs targets in flames on impact.",
    ),
    "bottle-of-acid": (
        "Bottle of Acid", CAT_WEAPON, 3, 0, 0,
        f"{ACT_EQUIP} | {ACT_USE} | {ACT_EXAMINE} | {ACT_DISCARD}",
        "Corrosive acid flask synthesized using high-concentration Infected Blood.",
    ),
    "compensator": (
        "Compensator", CAT_UPGRADE, 1, 0, 0,
        f"{ACT_COMBINE} | {ACT_EXAMINE} | {ACT_DISCARD}",
        "Muzzle compensator custom part. Combine with a compatible handgun to reduce recoil.",
    ),
    # Ammo
    "handgun-ammo": (
        "Handgun Ammo", CAT_AMMO, 60, 0, 0,
        f"{ACT_COMBINE} | {ACT_EXAMINE} | {ACT_DISCARD}",
        "9mm parabellum cartridges. Combine with an equipped handgun to reload.",
    ),
    "shotgun-shells": (
        "Shotgun Shells", CAT_AMMO, 24, 0, 0,
        f"{ACT_COMBINE} | {ACT_EXAMINE} | {ACT_DISCARD}",
        "12-gauge buckshot shells for the MSBG 500 shotgun.",
    ),
    "127x55mm-ammo": (
        "12.7x55mm Ammo", CAT_AMMO, 12, 0, 0,
        f"{ACT_COMBINE} | {ACT_EXAMINE} | {ACT_DISCARD}",
        "Heavy subsonic magnum rounds chambered for the Requiem revolver.",
    ),
    # Crafting & Blood
    "blood-collector": (
        "Blood Collector", CAT_KEY, 1, 0, 0,
        f"{ACT_COMBINE} | {ACT_EXAMINE}",
        "Portable hematology extraction unit. Stores harvested Infected Blood microsamples for field synthesis.",
    ),
    "infected-blood": (
        "Infected Blood", CAT_CRAFTING, 200, 0, 0,
        f"{ACT_COMBINE} | {ACT_EXAMINE}",
        "Coagulated infected blood sample. Harvested automatically into the Blood Collector for crafting.",
    ),
    "transfusion-bag": (
        "Transfusion Bag", CAT_CRAFTING, 200, 0, 0,
        f"{ACT_USE} | {ACT_COMBINE} | {ACT_EXAMINE} | {ACT_DISCARD}",
        "Sealed Rhodes Hill blood bag containing concentrated microsamples for the Blood Collector.",
    ),
    "scrap": (
        "Scrap", CAT_CRAFTING, 10, 0, 0,
        f"{ACT_COMBINE} | {ACT_EXAMINE} | {ACT_DISCARD}",
        "Salvaged metallic components and casings. Combine with Blood Collector (40 Blood: Handgun Ammo; 60 Blood: Hemolytic Injector).",
    ),
    "rare-metal": (
        "Rare Metal", CAT_CRAFTING, 5, 0, 0,
        f"{ACT_COMBINE} | {ACT_EXAMINE} | {ACT_DISCARD}",
        "High-density alloy slug. Combine with Blood Collector (80 Blood) to synthesize 12.7x55mm Ammo.",
    ),
    "empty-bottle": (
        "Empty Bottle", CAT_CRAFTING, 5, 0, 0,
        f"{ACT_COMBINE} | {ACT_EXAMINE} | {ACT_DISCARD}",
        "Sturdy glass vessel. Combine with Blood Collector (60 Blood: Molotov Cocktail; 80 Blood: Bottle of Acid).",
    ),
    "empty-injector": (
        "Empty Injector", CAT_CRAFTING, 5, 0, 0,
        f"{ACT_COMBINE} | {ACT_EXAMINE} | {ACT_DISCARD}",
        "Sterile medical injector shell. Combine with a Green Herb or Blood Collector to craft a Med Injector.",
    ),
    "ink-ribbon-tin": (
        "Ink Ribbon Tin", CAT_CRAFTING, 5, 0, 0,
        f"{ACT_COMBINE} | {ACT_EXAMINE} | {ACT_DISCARD}",
        "Empty metal spool tin. Combine with Blood Collector (40 Blood) to craft a usable Ink Ribbon.",
    ),
    "blood-specimen-converged": (
        "Blood Specimen (Converged)", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Vial of converged viral blood. Analyze at the Blood Lab laser microscope to unlock synthesis formulas.",
    ),
    "blood-specimen-denatured": (
        "Blood Specimen (Denatured)", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Denatured blood sample preserved in cold storage. Analyze at the Blood Lab laser microscope.",
    ),
    "blood-specimen-reversible": (
        "Blood Specimen (Reversible)", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Reversible strain specimen recovered from the Care Center. Analyze at the laser microscope.",
    ),
    "override-manual": (
        "Override Manual", CAT_UPGRADE, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Technical manual detailing Blood Collector capacity bypass. Increases maximum Blood storage to 150.",
    ),
    "crafting-recipe": (
        "Crafting Recipes - Molotov Cocktail", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Handwritten synthesis notes unlocking the Molotov Cocktail blood-crafting recipe.",
    ),
    # Utility / Misc Items
    "ink-ribbon": (
        "Ink Ribbon", CAT_MISC, 10, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE} | {ACT_DISCARD}",
        "Royal Type typewriter ribbon required to record progress at Save Points in Standard (Classic) difficulty.",
    ),
    "antique-coin": (
        "Antique Coin", CAT_MISC, 25, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Embossed collectible coin accepted by the locked glass display cabinets in the Parlor.",
    ),
    "lockpick": (
        "Lockpick", CAT_MISC, 5, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE} | {ACT_DISCARD}",
        "Single-use tension wrench and rake. Opens simple locked desk drawers and cabinets.",
    ),
    "hemolytic-injector": (
        "Hemolytic Injector", CAT_WEAPON, 3, 0, 0,
        f"{ACT_EQUIP} | {ACT_USE} | {ACT_EXAMINE} | {ACT_DISCARD}",
        "Lethal hemolytic syringe. Administer quietly from behind to eliminate an infected target instantly.",
    ),
    "tracking-module-common": (
        "Tracking Module (Common)", CAT_MISC, 5, 0, 0,
        f"{ACT_EXAMINE} | {ACT_DISCARD}",
        "Standard patient tracking transponder salvaged at Rhodes Hill. Tradeable for supply credit.",
    ),
    "tracking-module-rare": (
        "Tracking Module (Rare)", CAT_MISC, 5, 0, 0,
        f"{ACT_EXAMINE} | {ACT_DISCARD}",
        "High-grade encrypted tracking module used for senior Rhodes Hill personnel.",
    ),
    "tracking-module-legendary": (
        "Tracking Module (Legendary)", CAT_MISC, 5, 0, 0,
        f"{ACT_EXAMINE} | {ACT_DISCARD}",
        "Prototype executive tracking transponder bearing Umbrella-era serial markings.",
    ),
    # Upgrades & Floor Plans
    "hip-pouch": (
        "Hip Pouch", CAT_UPGRADE, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Tactical belt pouch. Use to permanently expand inventory capacity by 2 slots.",
    ),
    "care-center-west-wing-map": (
        "Care Center West Wing Map", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Architectural floor plan detailing all rooms and corridors in the Care Center West Wing.",
    ),
    "care-center-east-wing-map": (
        "Care Center East Wing Map", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Architectural floor plan detailing the Care Center East Wing, Blood Lab, and Isolation Ward.",
    ),
    "care-center-basement-floor-plan": (
        "Care Center Basement Floor Plan", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Sub-level engineering blueprint covering Processing, Holding Cells, Workshop, and Furnace.",
    ),
    "raccoon-roundup-map-rhodes-hill": (
        "Raccoon Roundup Map (Rhodes Hill)", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Souvenir map marking Mr. Raccoon Memoriam statue placements around Rhodes Hill.",
    ),
    # Charms
    "stakeout-takeout-charm": (
        "Stakeout Takeout Charm", CAT_CHARM, 1, 0, 0,
        f"{ACT_EQUIP} | {ACT_EXAMINE}",
        "Keepsake charm that boosts knife durability and close-quarters melee efficiency when equipped.",
    ),
    "connoisseur-charm": (
        "Connoisseur Charm", CAT_CHARM, 1, 0, 0,
        f"{ACT_EQUIP} | {ACT_EXAMINE}",
        "Ornate culinary charm that increases firearm firepower while equipped.",
    ),
    "eye-spy-charm": (
        "Eye Spy Charm", CAT_CHARM, 1, 0, 0,
        f"{ACT_EQUIP} | {ACT_EXAMINE}",
        "Silver eye charm that grants a chance to survive lethal attacks when equipped.",
    ),
    # Key Items
    "artificial-heart": (
        "Artificial Heart", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Synthetic cardiac organ stored in Cold Storage. Required to restore the anatomical specimen in the Examination Room.",
    ),
    "artificial-lungs": (
        "Artificial Lungs", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Sealed pulmonary unit recovered from the Organ Transport Box. Fits the Examination Room cadaver.",
    ),
    "organ-transport-box": (
        "Organ Transport Box", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Temperature-controlled biotransport container with a mechanical latch puzzle on its lid.",
    ),
    "pantry-key": (
        "Pantry Key", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Small brass key tagged 'Pantry'. Unlocks the locked Pantry door off the Kitchen.",
    ),
    "east-wing-keycard": (
        "East Wing Keycard", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Magnetic security pass granting access from Central Hall into the Care Center East Wing.",
    ),
    "west-wing-keycard": (
        "West Wing Keycard", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Magnetic security pass unlocking the West Wing security door off Central Hall.",
    ),
    "id-wristband-level-1": (
        "ID Wristband (Level 1)", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Patient identification band encoded with Level 1 Care Center door clearance.",
    ),
    "id-wristband-level-2": (
        "ID Wristband (Level 2)", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Upgraded identification band granting Level 2 access across East Wing medical rooms.",
    ),
    "id-wristband-level-3": (
        "ID Wristband (Level 3)", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Highest-clearance Care Center wristband. Unlocks restricted Isolation and Security doors.",
    ),
    "wrench": (
        "Wrench", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Heavy steel pipe wrench for turning seized valves and mechanical fittings.",
    ),
    "square-socket-wrench": (
        "Square Socket Wrench", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Specialized square-drive socket wrench used to open maintenance hatches in the Basement.",
    ),
    "screwdriver": (
        "Screwdriver", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Flathead electrician's screwdriver for removing panel covers and terminal screws.",
    ),
    "lighter": (
        "Lighter", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Brushed-metal flip lighter. Illuminates pitch-dark basement corridors and ignites fixtures.",
    ),
    "fuse": (
        "Fuse", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "High-amperage ceramic cartridge fuse needed to restore power to Care Center junction boxes.",
    ),
    "cherub-key": (
        "Cherub Key", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Ornate key topped with a sculpted cherub relief. Unlocks special doors in the Care Center.",
    ),
    "forklift-key": (
        "Forklift Key", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Ignition key for the heavy utility forklift parked in the Basement.",
    ),
    "corrosive": (
        "Corrosive", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Concentrated chemical solvent capable of dissolving rusted padlocks and sealed locks.",
    ),
    "joint-plug": (
        "Joint Plug", CAT_KEY, 3, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Heavy industrial power-coupling plug required to route current through Basement cells.",
    ),
    "red-jewel": (
        "Red Jewel", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Faceted crimson gemstone hidden inside the Unicorn Trinket Box. Fits the Parlor crest recess.",
    ),
    "unicorn-trinket-box": (
        "Unicorn Trinket Box", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Lacquered jewelry box embossed with a unicorn crest. Examine closely to release its secret clasp.",
    ),
    "star-quartz": (
        "Star Quartz", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Celestial quartz emblem engraved with a star. One of three reliefs for the Central Hall exit puzzle.",
    ),
    "moon-quartz": (
        "Moon Quartz", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Celestial quartz emblem engraved with a crescent moon. Fits the Central Hall exit puzzle.",
    ),
    "sun-quartz": (
        "Sun Quartz", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Celestial quartz emblem engraved with a radiant sun. Fits the Central Hall exit puzzle.",
    ),
    "severed-hand": (
        "Severed Hand", CAT_KEY, 1, 0, 0,
        f"{ACT_USE} | {ACT_EXAMINE}",
        "Preserved hand carrying biometric print data needed to bypass scanner locks.",
    ),
    "leatherbound-notebook": (
        "Leatherbound Notebook", CAT_KEY, 1, 0, 0,
        f"{ACT_COMBINE} | {ACT_EXAMINE}",
        "The Chairman's embossed leather notebook. Its top page has deep indentations from a removed note.",
    ),
    "pencil": (
        "Pencil", CAT_KEY, 1, 0, 0,
        f"{ACT_COMBINE} | {ACT_EXAMINE}",
        "Graphite pencil found in the Chairman's Office. Combine with the Leatherbound Notebook to reveal hidden writing.",
    ),
}


def slug_from_img(img_path: str) -> str:
    base = os.path.basename(img_path.split("?")[0])
    return os.path.splitext(base)[0]


def parse_quantity(title: str, slug: str) -> int:
    # Patterns:
    # "Handgun Ammo (1×10)" -> 10
    # "Infected Blood (2×50)" -> 100
    # "Tracking Module (Common) (1×2,700)" -> 1 (2700 is credit value, not count)
    # "3 Antique Coins" -> 3
    # "2 Ink Ribbon Tins" -> 2
    if "tracking-module" in slug:
        return 1
    m = re.search(r"\((\d+)\s*[×x]\s*([\d,]+)\)", title)
    if m:
        a = int(m.group(1))
        b = int(m.group(2).replace(",", ""))
        return max(1, a * b)
    m = re.match(r"^\s*(\d+)\s*[×x]?\s+", title)
    if m:
        return max(1, int(m.group(1)))
    return 1


def download_icon(slug: str) -> str:
    os.makedirs(ICON_CACHE, exist_ok=True)
    fp = os.path.join(ICON_CACHE, f"{slug}.png")
    if not os.path.exists(fp):
        url = f"https://www.evilresource.com/images/data/thumbnails/re9/{slug}.png"
        req = urllib.request.Request(url, headers={"User-Agent": "Mozilla/5.0"})
        with urllib.request.urlopen(req, timeout=20) as resp:
            raw = resp.read()
        with open(fp, "wb") as f:
            f.write(raw)
    return fp


def remove_black_bg(im: Image.Image) -> Image.Image:
    """Flood-fill exterior near-black pixels to transparent alpha with soft edge."""
    rgba = im.convert("RGBA")
    w, h = rgba.size
    px = rgba.load()

    visited = bytearray(w * h)
    q = collections.deque()

    def is_bg(r, g, b):
        return max(r, g, b) <= 14

    for x in range(w):
        for y in (0, h - 1):
            r, g, b, _ = px[x, y]
            if is_bg(r, g, b) and not visited[y * w + x]:
                visited[y * w + x] = 1
                q.append((x, y))
    for y in range(h):
        for x in (0, w - 1):
            r, g, b, _ = px[x, y]
            if is_bg(r, g, b) and not visited[y * w + x]:
                visited[y * w + x] = 1
                q.append((x, y))

    while q:
        x, y = q.popleft()
        px[x, y] = (0, 0, 0, 0)
        for nx, ny in ((x - 1, y), (x + 1, y), (x, y - 1), (x, y + 1)):
            if 0 <= nx < w and 0 <= ny < h:
                idx = ny * w + nx
                if not visited[idx]:
                    r, g, b, _ = px[nx, ny]
                    if is_bg(r, g, b):
                        visited[idx] = 1
                        q.append((nx, ny))

    # Soften 1-px dark fringe adjacent to transparent background & double icon brightness
    for y in range(h):
        for x in range(w):
            r, g, b, a = px[x, y]
            if a == 0:
                continue
            adj_trans = False
            for nx, ny in ((x - 1, y), (x + 1, y), (x, y - 1), (x, y + 1)):
                if 0 <= nx < w and 0 <= ny < h and px[nx, ny][3] == 0:
                    adj_trans = True
                    break
            if adj_trans:
                lum = max(r, g, b)
                if lum < 28:
                    a = int(255 * lum / 28)
            r = min(255, int(round(r * 2.0)))
            g = min(255, int(round(g * 2.0)))
            b = min(255, int(round(b * 2.0)))
            px[x, y] = (r, g, b, a)
    return rgba


def parse_area_poly(area: dict):
    coords = [float(x) for x in area["coords"].split(",")]
    if area.get("shape") == "rect":
        x0, y0, x1, y1 = coords
        return [(x0, y0), (x1, y0), (x1, y1), (x0, y1)]
    return [(coords[i], coords[i + 1]) for i in range(0, len(coords) - 1, 2)]


def point_in_poly(x: float, y: float, poly) -> bool:
    inside = False
    n = len(poly)
    j = n - 1
    for i in range(n):
        xi, yi = poly[i]
        xj, yj = poly[j]
        if ((yi > y) != (yj > y)) and (
            x < (xj - xi) * (y - yi) / ((yj - yi) + 1e-12) + xi
        ):
            inside = not inside
        j = i
    return inside


def tri_contains(ax, ay, bx, by, cx, cy, px, py) -> bool:
    v0x, v0y = cx - ax, cy - ay
    v1x, v1y = bx - ax, by - ay
    v2x, v2y = px - ax, py - ay
    dot00 = v0x * v0x + v0y * v0y
    dot01 = v0x * v1x + v0y * v1y
    dot02 = v0x * v2x + v0y * v2y
    dot11 = v1x * v1x + v1y * v1y
    dot12 = v1x * v2x + v1y * v2y
    denom = dot00 * dot11 - dot01 * dot01
    if abs(denom) < 1e-12:
        return False
    inv = 1.0 / denom
    u = (dot11 * dot02 - dot01 * dot12) * inv
    v = (dot00 * dot12 - dot01 * dot02) * inv
    return u >= -1e-4 and v >= -1e-4 and (u + v) <= 1.0001


def seg_dist(px, py, x0, y0, x1, y1) -> float:
    dx, dy = x1 - x0, y1 - y0
    l2 = dx * dx + dy * dy
    if l2 <= 1e-12:
        return math.hypot(px - x0, py - y0)
    t = max(0.0, min(1.0, ((px - x0) * dx + (py - y0) * dy) / l2))
    return math.hypot(px - (x0 + dx * t), py - (y0 + dy * t))


def dir_bias_from_desc(desc: str):
    d = desc.lower()
    bx, by = 0.0, 0.0
    if "north" in d or "top" in d:
        by -= 0.55
    if "south" in d or "bottom" in d:
        by += 0.55
    if "west" in d or "left" in d:
        bx -= 0.55
    if "east" in d or "right" in d:
        bx += 0.55
    return bx, by


def c_escape(s: str) -> str:
    return (
        s.replace("\\", "\\\\")
        .replace('"', '\\"')
        .replace("\n", " ")
        .replace("\r", "")
    )


def main():
    if os.path.exists(ER_SRC):
        er = json.load(open(ER_SRC))
        with open(REPO_SRC, "w") as f:
            json.dump(er, f, indent=2)
    else:
        er = json.load(open(REPO_SRC))

    irmap = irmap_format.load(MAP_PATH)
    nav_verts = irmap["nav_verts"]

    # Pre-group nav triangles and solid walls per floor
    floor_tris = {f: [] for f in range(4)}
    for t in irmap["nav_tris"]:
        v0, v1, v2 = t["v"]
        a, b, c = nav_verts[v0], nav_verts[v1], nav_verts[v2]
        minx = min(a[0], b[0], c[0])
        maxx = max(a[0], b[0], c[0])
        miny = min(a[1], b[1], c[1])
        maxy = max(a[1], b[1], c[1])
        floor_tris[t["floor_id"]].append((a[0], a[1], b[0], b[1], c[0], c[1], minx, maxx, miny, maxy))

    floor_walls = {f: [] for f in range(4)}
    for w in irmap["walls"]:
        floor_walls[w["floor_id"]].append((w["x0"], w["y0"], w["x1"], w["y1"]))
    for sh in irmap["shutters"]:
        floor_walls[sh["floor_id"]].append((sh["x0"], sh["y0"], sh["x1"], sh["y1"]))

    def is_walkable(fid: int, x: float, y: float) -> bool:
        for ax, ay, bx, by, cx, cy, minx, maxx, miny, maxy in floor_tris[fid]:
            if minx <= x <= maxx and miny <= y <= maxy:
                if tri_contains(ax, ay, bx, by, cx, cy, x, y):
                    return True
        return False

    def wall_clearance(fid: int, x: float, y: float) -> float:
        best = 1e9
        for x0, y0, x1, y1 in floor_walls[fid]:
            if min(x0, x1) - 30.0 <= x <= max(x0, x1) + 30.0 and min(y0, y1) - 30.0 <= y <= max(y0, y1) + 30.0:
                d = seg_dist(x, y, x0, y0, x1, y1)
                if d < best:
                    best = d
        return best

    # Compute bounding-box affine fit per floor
    floor_xform = {}
    for mname, fid in FLOOR_MAP.items():
        tris = floor_tris[fid]
        wminx = min(t[6] for t in tris)
        wmaxx = max(t[7] for t in tris)
        wminy = min(t[8] for t in tris)
        wmaxy = max(t[9] for t in tris)
        all_pts = [p for a in er["floors"][mname] for p in parse_area_poly(a)]
        eminx = min(p[0] for p in all_pts)
        emaxx = max(p[0] for p in all_pts)
        eminy = min(p[1] for p in all_pts)
        emaxy = max(p[1] for p in all_pts)
        sx = (wmaxx - wminx) / (emaxx - eminx)
        sy = (wmaxy - wminy) / (emaxy - eminy)
        floor_xform[fid] = (wminx, wminy, eminx, eminy, sx, sy)

    # Collect all valid Standard (Classic) items
    used_slugs = set(["mixed-herb-ggg", "bottle-of-acid"])
    raw_spawns = []
    for mname, fid in FLOOR_MAP.items():
        wminx, wminy, eminx, eminy, sx, sy = floor_xform[fid]
        for area in er["floors"][mname]:
            url = area["href"]
            room_name = area.get("alt", "").replace("Image of ", "").strip()
            if not room_name:
                room_name = url.split("/")[-1].replace("-", " ").title()
            poly_er = parse_area_poly(area)
            poly_w = [(wminx + (x - eminx) * sx, wminy + (y - eminy) * sy) for x, y in poly_er]
            room_items = []
            for it in er["rooms"].get(url, []):
                if it["cat"] in ("enemies", "characters", "files"):
                    continue
                slug = slug_from_img(it["img"])
                if slug in SKIP_SLUGS:
                    continue
                if slug not in ITEM_META:
                    print(f"WARNING: unknown slug {slug} ({it['title']}) in {room_name}")
                    continue
                qty = parse_quantity(it["title"], slug)
                used_slugs.add(slug)
                room_items.append((slug, qty, it["desc"]))
            if not room_items:
                continue

            # Sample candidate walkable grid points strictly inside poly_w
            pminx = min(p[0] for p in poly_w)
            pmaxx = max(p[0] for p in poly_w)
            pminy = min(p[1] for p in poly_w)
            pmaxy = max(p[1] for p in poly_w)
            pw = max(1.0, pmaxx - pminx)
            ph = max(1.0, pmaxy - pminy)
            step = max(4.0, min(10.0, min(pw, ph) / 10.0))

            cands = []
            y = pminy + step * 0.5
            while y < pmaxy:
                x = pminx + step * 0.5
                while x < pmaxx:
                    if point_in_poly(x, y, poly_w) and is_walkable(fid, x, y):
                        clr = wall_clearance(fid, x, y)
                        cands.append((x, y, clr))
                    x += step
                y += step

            if not cands:
                # Expand slightly around polygon bbox to find nearest walkable triangle centroid
                cx = 0.5 * (pminx + pmaxx)
                cy = 0.5 * (pminy + pmaxy)
                best_t = None
                best_d = 1e18
                for t in floor_tris[fid]:
                    tx = (t[0] + t[2] + t[4]) / 3.0
                    ty = (t[1] + t[3] + t[5]) / 3.0
                    d = math.hypot(tx - cx, ty - cy)
                    if d < best_d:
                        best_d = d
                        best_t = (tx, ty)
                cands.append((best_t[0], best_t[1], wall_clearance(fid, best_t[0], best_t[1])))

            # Room interior bbox of walkable candidates
            cminx = min(c[0] for c in cands)
            cmaxx = max(c[0] for c in cands)
            cminy = min(c[1] for c in cands)
            cmaxy = max(c[1] for c in cands)
            ccx = 0.5 * (cminx + cmaxx)
            ccy = 0.5 * (cminy + cmaxy)
            chw = max(4.0, 0.5 * (cmaxx - cminx))
            chh = max(4.0, 0.5 * (cmaxy - cminy))

            placed_in_room = []
            for idx_in_room, (slug, qty, desc) in enumerate(room_items):
                bx, by = dir_bias_from_desc(desc)
                # Deterministic angular spread if no directional hint
                if bx == 0.0 and by == 0.0 and len(room_items) > 1:
                    ang = 2.0 * math.pi * idx_in_room / len(room_items)
                    bx = 0.35 * math.cos(ang)
                    by = 0.35 * math.sin(ang)
                tx = ccx + bx * chw
                ty = ccy + by * chh

                best_pt = None
                best_score = -1e18
                for x, y, clr in cands:
                    # Prefer proximity to directional target, clear of walls, far from other items
                    d_target = math.hypot(x - tx, y - ty)
                    min_other = 999.0
                    for px, py in placed_in_room:
                        d = math.hypot(x - px, y - py)
                        if d < min_other:
                            min_other = d
                    sep_pen = 0.0
                    if min_other < 14.0:
                        sep_pen = (14.0 - min_other) * 12.0
                    clr_bonus = min(clr, 9.0) * 2.5
                    score = clr_bonus - d_target * 0.5 - sep_pen
                    if score > best_score:
                        best_score = score
                        best_pt = (x, y)

                placed_in_room.append(best_pt)
                raw_spawns.append({
                    "slug": slug,
                    "floor_id": fid,
                    "x": round(best_pt[0], 2),
                    "y": round(best_pt[1], 2),
                    "qty": qty,
                    "room": room_name,
                    "hint": desc[:96],
                })

    # Order slugs deterministically
    ordered_slugs = sorted(used_slugs)
    print(f"Unique item defs: {len(ordered_slugs)} | Map spawns: {len(raw_spawns)}")
    per_floor = collections.Counter(s["floor_id"] for s in raw_spawns)
    print("Spawns per floor:", {FLOOR_NAMES[k]: per_floor[k] for k in range(4)})

    # Download all icons in parallel
    with ThreadPoolExecutor(max_workers=8) as ex:
        icon_paths = dict(zip(ordered_slugs, ex.map(download_icon, ordered_slugs)))

    # Pack RGBA texture atlas: 10 columns x ceil(N/10) rows of 96x96 cells (power-of-two height)
    cell = 96
    pad = 4
    cols = 10
    rows = (len(ordered_slugs) + cols - 1) // cols
    atlas_w = 1024
    atlas_h = 1024
    assert cols * cell <= atlas_w and rows * cell <= atlas_h

    atlas = Image.new("RGBA", (atlas_w, atlas_h), (0, 0, 0, 0))
    uv_map = {}
    for i, slug in enumerate(ordered_slugs):
        col = i % cols
        row = i // cols
        im = remove_black_bg(Image.open(icon_paths[slug]))
        # Aspect-fit into (cell - 2*pad) x (cell - 2*pad)
        max_dim = cell - 2 * pad
        scale = min(max_dim / im.width, max_dim / im.height)
        nw = max(1, int(round(im.width * scale)))
        nh = max(1, int(round(im.height * scale)))
        im_r = im.resize((nw, nh), Image.Resampling.LANCZOS)
        ox = col * cell + (cell - nw) // 2
        oy = row * cell + (cell - nh) // 2
        atlas.paste(im_r, (ox, oy), im_r)
        # Tight UV inside cell (excluding 1px border bleed)
        u0 = (col * cell + 1.0) / atlas_w
        v0 = (row * cell + 1.0) / atlas_h
        u1 = ((col + 1) * cell - 1.0) / atlas_w
        v1 = ((row + 1) * cell - 1.0) / atlas_h
        uv_map[slug] = (u0, v0, u1, v1)

    os.makedirs(os.path.dirname(ATLAS_PATH), exist_ok=True)
    atlas.save(ATLAS_PATH, optimize=True)
    print(f"Wrote {ATLAS_PATH} ({atlas_w}x{atlas_h}, {os.path.getsize(ATLAS_PATH)} bytes)")

    # Emit src/items_data.h
    slug_to_id = {slug: idx for idx, slug in enumerate(ordered_slugs)}
    lines = []
    lines.append("/* Auto-generated by tools/build_items.py from Evil Resource Standard (Classic). */")
    lines.append("#ifndef IR_ITEMS_DATA_H")
    lines.append("#define IR_ITEMS_DATA_H")
    lines.append("")
    lines.append("#include \"items.h\"")
    lines.append("")
    lines.append(f"#define IR_ITEM_ATLAS_WIDTH {atlas_w}u")
    lines.append(f"#define IR_ITEM_ATLAS_HEIGHT {atlas_h}u")
    lines.append(f"#define IR_ITEM_DEF_COUNT {len(ordered_slugs)}u")
    lines.append(f"#define IR_MAP_ITEM_COUNT {len(raw_spawns)}u")
    lines.append("")
    # Named enum constants for recipes/actions
    lines.append("typedef enum IrItemId {")
    for idx, slug in enumerate(ordered_slugs):
        cname = "IR_ITEM_" + re.sub(r"[^A-Z0-9]+", "_", slug.upper())
        lines.append(f"  {cname} = {idx},")
    lines.append("} IrItemId;")
    lines.append("")
    lines.append("static const IrItemDef IR_ITEM_DEFS[IR_ITEM_DEF_COUNT] = {")
    for idx, slug in enumerate(ordered_slugs):
        name, cat, max_stack, heal, mag_cap, acts, desc = ITEM_META[slug]
        u0, v0, u1, v1 = uv_map[slug]
        lines.append(
            f'  {{ {idx}u, "{c_escape(slug)}", "{c_escape(name)}", {cat}, '
            f"{acts}, {max_stack}u, {heal}u, {mag_cap}u, "
            f"{u0:.6f}f, {v0:.6f}f, {u1:.6f}f, {v1:.6f}f, "
            f'"{c_escape(desc)}" }},'
        )
    lines.append("};")
    lines.append("")
    lines.append("static const IrMapItemInit IR_MAP_ITEM_SPAWNS[IR_MAP_ITEM_COUNT] = {")
    for idx, sp in enumerate(raw_spawns):
        did = slug_to_id[sp["slug"]]
        lines.append(
            f'  {{ {did}u, {sp["floor_id"]}u, {sp["x"]:.2f}f, {sp["y"]:.2f}f, '
            f'{sp["qty"]}u, "{c_escape(sp["room"])}" }},'
        )
    lines.append("};")
    lines.append("")
    lines.append("#endif")
    lines.append("")

    with open(HEADER_PATH, "w") as f:
        f.write("\n".join(lines))
    print(f"Wrote {HEADER_PATH} ({len(lines)} lines)")

    # Generate visual audit overlays per floor on top of build/audit/overlay_{F}.png
    os.makedirs(AUDIT_DIR, exist_ok=True)
    ms = json.load(open(os.path.join(ROOT, "tools", "map_source.json")))
    cal_by_f = {f["id"]: f["calibration"] for f in ms["floors"]}
    for fid in range(4):
        ov_path = os.path.join(AUDIT_DIR, f"overlay_{FLOOR_NAMES[fid]}.png")
        if not os.path.exists(ov_path):
            continue
        im = Image.open(ov_path).convert("RGBA")
        cal = cal_by_f[fid]
        ox, oy, sc = cal["px_origin_x"], cal["px_origin_y"], cal["px_per_world_unit"]
        for sp in raw_spawns:
            if sp["floor_id"] != fid:
                continue
            px = int(round(sp["x"] * sc + ox))
            py = int(round(sp["y"] * sc + oy))
            icon = remove_black_bg(Image.open(icon_paths[sp["slug"]])).resize((28, 22), Image.Resampling.LANCZOS)
            im.paste(icon, (px - 14, py - 11), icon)
        out_path = os.path.join(AUDIT_DIR, f"items_overlay_{FLOOR_NAMES[fid]}.png")
        im.save(out_path)
    print(f"Wrote item audit overlays to {AUDIT_DIR}/items_overlay_*.png")


if __name__ == "__main__":
    main()
