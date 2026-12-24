"""Builds HolsterThrowables.esp (ESL-flagged, HEDR 1.71, form version 44, master: Skyrim.esm).

The binary DATA blocks are the vanilla layouts (iron dagger, contact fire damage, frost slow, steel
bolt projectile, oil hazard) with only the fields named below changed.

Usage: python make_esp.py <output.esp>
"""
import struct
import sys

FORM_VERSION = 44
ESL_FLAG = 0x200
OURS = 0x01000000
MESH = "HolsterThrowables\\"

# Skyrim.esm
EITHER_HAND = 0x00013F44
KW_VENDOR_WEAPON, KW_DAGGER, KW_FIRE, KW_SLOW = 0x0008F958, 0x0001E713, 0x0001CEAD, 0x000B729E
FORGE = 0x00088105

# The five tiers: name, ingot, weapon material keyword, value multiplier. Power comes from the DLL (INI).
TIERS = [
    ("Iron", 0x0005ACE4, 0x0001E718, 1.0),
    ("Steel", 0x0005ACE5, 0x0001E719, 1.6),
    ("Dwarven", 0x000DB8A2, 0x0001E71A, 2.5),
    ("Orichalcum", 0x0005AD99, 0x0001E71C, 3.5),
    ("Ebony", 0x0005AD9D, 0x0001E71E, 6.0),
]


def sub(tag, data):
    return tag.encode() + struct.pack("<H", len(data)) + data


def z(s):
    return s.encode("cp1252") + b"\0"


def fid(local):
    return OURS | local


def record(tag, local, *subs, flags=0):
    body = b"".join(subs)
    form = 0 if local is None else fid(local)
    return tag.encode() + struct.pack("<IIIIHH", len(body), flags, form, 0, FORM_VERSION, 0) + body


def group(label, records):
    body = b"".join(records)
    return b"GRUP" + struct.pack("<I", 24 + len(body)) + label.encode() + struct.pack("<IIHH", 0, 0, FORM_VERSION, 0) + body


def obnd(x0, y0, z0, x1, y1, z1):
    return sub("OBND", struct.pack("<6h", x0, y0, z0, x1, y1, z1))


def patch(base, **fields):
    """fields: o<hex offset>=(format, value)"""
    d = bytearray(base)
    for k, (fmt, v) in fields.items():
        struct.pack_into("<" + fmt, d, int(k[1:], 16), v)
    return bytes(d)


def u32(*v):
    return struct.pack("<%dI" % len(v), *v)


# ---------------------------------------------------------------- weapons (holsterable as daggers)
DAGGER_DNAM = bytes.fromhex(
    "020000006666a63f3333333f40000000000000000000000000ff0100000000000000000000000000000100000000803f"
    "0000003f0000003f0000803fc3f5a83e000000000000000000000000060000000000000000000000ffffffff0000000000000000")


def weapon(local, stat, edid, name, desc, mesh, bounds, value, weight, material):
    return record(
        "WEAP", local,
        sub("EDID", z(edid)), obnd(*bounds), sub("FULL", z(name)), sub("MODL", z(MESH + mesh)),
        sub("ETYP", u32(0x00013F42)), sub("BIDS", u32(0x000183FF)), sub("BAMT", u32(0x000774C2)),
        sub("KSIZ", u32(3)), sub("KWDA", u32(KW_DAGGER, KW_VENDOR_WEAPON, material)),
        sub("DESC", z(desc)), sub("INAM", u32(0x00013CAC)), sub("WNAM", u32(fid(stat))),
        sub("TNAM", u32(0x0003C730)), sub("NAM9", u32(0x0003CED9)), sub("NAM8", u32(0x0003CEDB)),
        sub("DATA", struct.pack("<IfH", value, weight, 2)), sub("DNAM", DAGGER_DNAM),
        sub("CRDT", bytes.fromhex("010012000000803f01000000010000000000000000000000")), sub("VNAM", u32(2)))


def static(local, edid, mesh, bounds):
    return record("STAT", local, sub("EDID", z(edid)), obnd(*bounds), sub("MODL", z(MESH + mesh)), sub("DNAM", struct.pack("<fI", 90.0, 0)))


def activator(local, edid, mesh, bounds):
    return record("ACTI", local, sub("EDID", z(edid)), obnd(*bounds), sub("MODL", z(MESH + mesh)), sub("PNAM", u32(0)), sub("FNAM", b"\0\0"))


# ---------------------------------------------------------------- magic
# HazardFireDamageFFContact: fire-and-forget, contact, value modifier on Health
FIRE = bytes.fromhex(
    "051822100000a04000000000140000002900000000000000ec4001009a99993e12b20100000000000000000000000000"
    "0000003f000000400000803f000000000000000018000000842e0100000000000100000001000000ffffffff11b20100"
    "00000000afc201000000803f000000000000803f00000000000000000000000000000000000000000000000000000000"
    "0000000000000000")
# FrostSlowFFContact: peak value modifier on SpeedMult
SLOW = bytes.fromhex(
    "079820100000000000000000140000002b00000000000000000000000000803f00000000000000000000000000000000"
    "00000000000000000000000000000000220000001e00000000000000000000000100000001000000ffffffff00000000"
    "00000000000000000000803f000000000000803f00000000000000000000000000000000000000000000000000000000"
    "0000000000000000")


def effect(local, edid, name, data, keywords=()):
    kw = sub("KSIZ", u32(len(keywords))) + sub("KWDA", u32(*keywords)) if keywords else b""
    return record("MGEF", local, sub("EDID", z(edid)), sub("FULL", z(name)), kw, sub("DATA", data), sub("DNAM", b"\0"))


def spell(local, edid, name, delivery, effects):
    spit = struct.pack("<IIIfIIfII", 0, 0x1 | 0x200000, 0, 0.0, 1, delivery, 0.0, 0, 0)  # manual cost, no absorb/reflect; fire and forget
    fx = b"".join(sub("EFID", u32(fid(e))) + sub("EFIT", struct.pack("<fII", mag, 0, dur)) for e, mag, dur in effects)
    return record("SPEL", local, sub("EDID", z(edid)), obnd(0, 0, 0, 0, 0, 0), sub("FULL", z(name)), sub("ETYP", u32(EITHER_HAND)),
                  sub("DESC", b"\0"), sub("SPIT", spit), fx)


NONE = ("i", -1)
ZERO = ("I", 0)
plain = dict(o0C=NONE, o10=NONE, o18=ZERO, o1C=("f", 0.0), o20=ZERO, o24=ZERO, o48=ZERO, o4C=ZERO, o5C=ZERO, o60=ZERO, o64=ZERO)

effects = [
    effect(0x810, "HT_FireBurst", "Molotov", patch(FIRE, o0C=NONE, o48=ZERO), [KW_FIRE]),
    effect(0x811, "HT_FireBurn", "Burning", patch(FIRE, o0C=NONE, o48=ZERO, o1C=("f", 0.0)), [KW_FIRE]),
    effect(0x812, "HT_CaltropWound", "Caltrops", patch(FIRE, **plain)),
    effect(0x813, "HT_CaltropSlow", "Caltrops", patch(SLOW, o0C=NONE, o10=NONE, o18=ZERO, o20=ZERO, o24=ZERO, o5C=ZERO, o60=ZERO, o64=ZERO), [KW_SLOW]),
    # aimed, with our bolt projectile and the arrow impact set
    effect(0x814, "HT_SentryBolt", "Sentry Bolt", patch(FIRE, **{**plain, "o48": ("I", fid(0x824)), "o54": ("I", 2), "o64": ("I", 0x000193B9)})),
]
spells = [
    spell(0x820, "HT_BurstSpell", "Molotov", 1, [(0x810, 30.0, 0)]),
    spell(0x821, "HT_BurnSpell", "Burning", 1, [(0x811, 8.0, 3)]),
    spell(0x822, "HT_CaltropSpell", "Caltrops", 1, [(0x812, 10.0, 0), (0x813, 50.0, 4)]),
    spell(0x823, "HT_BoltSpell", "Sentry Bolt", 2, [(0x814, 18.0, 0)]),
] + [spell(0x850 + i, "HT_BoltSpell" + TIERS[i + 1][0], "Sentry Bolt", 2, [(0x814, 18.0, 0)]) for i in range(4)]

# DLC1BoltSteelProjectile, made a missile (a spell can launch it), flat and with a short range
BOLT = bytes.fromhex(
    "c00040003333b33e00c0a84500606a47000000000000000000000000000000000000000000000000b4f2030000000000"
    "0000a0400000803f000000000000000000000000000000000000003f000000000000803e0000000000000000")
projectile = record(
    "PROJ", 0x824, sub("EDID", z("HT_SentryBoltProjectile")), obnd(-4, -43, -9, 4, 0, 9), sub("FULL", z("Sentry Bolt")),
    sub("MODL", z("DLC01\\Weapons\\Crossbow\\BoltProjectile.nif")),
    sub("DATA", patch(BOLT, o00=("H", 0), o02=("H", 1), o04=("f", 0.0), o08=("f", 4000.0), o0C=("f", 7000.0))),
    sub("NAM1", b"\0"), sub("VNAM", u32(1)))

explosion = record(
    "EXPL", 0x825, sub("EDID", z("HT_MolotovExplosion")), obnd(-57, -60, -9, 57, 60, 33), sub("MODL", z("Magic\\FireBallExpSmall01.nif")),
    # light, sound 1, sound 2, impact data, placed object, projectile, force, damage, radius, IS radius, offset, flags, sound level
    sub("DATA", struct.pack("<6I5fII", 0x0001CBB3, 0, 0, 0x00026113, 0, 0, 3.0, 0.0, 170.0, 400.0, 0.0, 1, 1)))


def hazard(local, edid, mesh, bounds, radius, light, sound):
    # limit, radius, lifetime, IS radius, target interval, flags (drop to ground), spell (none: the DLL deals the damage), light, impact, sound
    return record("HAZD", local, sub("EDID", z(edid)), obnd(*bounds), sub("MODL", z(mesh)),
                  sub("DATA", struct.pack("<I4fI4I", 0, radius, 10.0, 0.0, 1.0, 0x10, 0, light, 0, sound)))


# one pool and one flame per tier: the DLL sets each one's lifetime from the INI
POOL_IDS = [0x826, 0x854, 0x855, 0x856, 0x857]
FLAME_IDS = [0x827, 0x858, 0x859, 0x85A, 0x85B]
hazards = []
for i, (tier, *_rest) in enumerate(TIERS):
    sfx = "" if i == 0 else tier
    hazards.append(hazard(POOL_IDS[i], "HT_MolotovPool" + sfx, "Effects\\FXFireOilHazard.nif", (-80, -80, 0, 80, 80, 8), 4.0, 0x0003B9B1, 0x0010352F))
    hazards.append(hazard(FLAME_IDS[i], "HT_MolotovFlame" + sfx, "Effects\\FXFire02New.nif", (-30, -30, 0, 30, 30, 8), 1.8, 0, 0))
art = record("ARTO", 0x828, sub("EDID", z("HT_RagFireArt")), obnd(0, 0, 0, 0, 0, 0), sub("MODL", z(MESH + "HT_RagFire.nif")), sub("DNAM", u32(1)))

# ---------------------------------------------------------------- items, scenery, recipes
B_MOLOTOV, B_POUCH, B_FOLDED = (-7, -9, -7, 7, 15, 7), (-4, -4, -8, 4, 11, 7), (-12, -18, -5, 12, 13, 7)
B_SENTRY, B_CALTROP = (-20, -30, 0, 20, 30, 60), (-5, -5, 0, 5, 5, 6)

def recipe(local, edid, bench, made, count, parts):
    parts = sorted(parts)
    return record("COBJ", local, sub("EDID", z(edid)), sub("COCT", u32(len(parts))), *[sub("CNTO", u32(i, n)) for i, n in parts],
                  sub("CNAM", u32(fid(made))), sub("BNAM", u32(bench)), sub("NAM1", struct.pack("<H", count)))


# kind: (weapon IDs for the five tiers, 1st-person static, editor ID, name, description, mesh, bounds, base value, weight,
#        ingots per craft, items per craft)
KINDS = [
    ([0x800, 0x840, 0x841, 0x842, 0x843], 0x803, "Molotov", "Molotov", "Throw it hard: it shatters into burning oil.",
     "HT_Molotov.nif", B_MOLOTOV, 20, 0.5, 1, 2),
    ([0x801, 0x844, 0x845, 0x846, 0x847], 0x804, "CaltropPouch", "Caltrops", "Bursts where it lands and scatters caltrops that wound and slow.",
     "HT_CaltropPouch.nif", B_POUCH, 15, 1.0, 1, 2),
    ([0x802, 0x848, 0x849, 0x84A, 0x84B], 0x805, "SentryFolded", "Sentry", "Unfolds where it lands and shoots your enemies until its bolts run out. Single use.",
     "HT_SentryFolded.nif", B_FOLDED, 90, 4.0, 3, 1),
]
POWER_NOTE = ["", " Hits harder and lasts longer than iron.", " Much stronger than steel.", " Stronger still than dwarven.", " The strongest there is."]

weapons, recipes = [], []
recipe_id = 0x860
for ids, stat, edid, name, desc, mesh, bounds, value, weight, ingots, made in KINDS:
    for i, (tier, ingot, material, value_mult) in enumerate(TIERS):
        # tier 1 keeps the 1.0 editor IDs and form IDs, so items already in a save stay valid
        weapons.append(weapon(ids[i], stat, "HT_" + edid + ("" if i == 0 else tier), tier + " " + name, desc + POWER_NOTE[i], mesh, bounds,
                              int(value * value_mult), weight, material))
        recipes.append(recipe(recipe_id, "HT_Recipe" + edid + tier, FORGE, ids[i], made, [(ingot, ingots)]))
        recipe_id += 1
statics = [
    static(0x803, "HT_1stMolotov", "HT_Molotov.nif", B_MOLOTOV),
    static(0x804, "HT_1stCaltropPouch", "HT_CaltropPouch.nif", B_POUCH),
    static(0x805, "HT_1stSentryFolded", "HT_SentryFolded.nif", B_FOLDED),
]
activators = [
    activator(0x806, "HT_Caltrop", "HT_Caltrop.nif", B_CALTROP),
    activator(0x807, "HT_Sentry", "HT_Sentry.nif", B_SENTRY),
]



# The MCM: a start-game-enabled quest running HolsterThrowables_MCM (SkyUI). The DLL calls its OnGameReload after each load.
def wstr(t):
    return struct.pack("<H", len(t)) + t.encode()


mcm_vmad = struct.pack("<hhH", 5, 2, 1) + wstr("HolsterThrowables_MCM") + b"\0" + struct.pack("<H", 0)
quests = [record("QUST", 0x880, sub("EDID", z("HT_MCMQuest")), sub("VMAD", mcm_vmad), sub("FULL", z("Holster Throwables")),
                 sub("DNAM", bytes.fromhex("110100ff0000000000000000")), sub("NEXT", b""), sub("ANAM", struct.pack("<I", 0)))]

groups = [("ACTI", activators), ("ARTO", [art]), ("COBJ", recipes), ("EXPL", [explosion]), ("HAZD", hazards), ("MGEF", effects),
          ("PROJ", [projectile]), ("QUST", quests), ("SPEL", spells), ("STAT", statics), ("WEAP", weapons)]


def main(out):
    n = sum(len(r) for _, r in groups) + len(groups)
    head = record("TES4", None, sub("HEDR", struct.pack("<fII", 1.71, n, 0x900)), sub("CNAM", z("HolsterThrowables")),
                  sub("SNAM", z("Molotovs, caltrops and a sentry in five metal tiers, drawn from VRIK holsters into the off hand with HIGGS (needs HolsterThrowables.dll 2.2).")),
                  sub("MAST", z("Skyrim.esm")), sub("DATA", bytes(8)), flags=ESL_FLAG)
    with open(out, "wb") as f:
        f.write(head + b"".join(group(t, r) for t, r in groups))


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "HolsterThrowables.esp")
