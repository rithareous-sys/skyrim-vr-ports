"""Builds CrossbowLeverStamina.esp (ESL-flagged, HEDR 1.71, form version 44, master: Skyrim.esm).

It holds only the MCM: a start-game-enabled quest running CrossbowLeverStamina_MCM (SkyUI). The DLL calls its
OnGameReload after each load (SkyUI normally does that from a player alias).

Usage: python make_esp.py <output.esp>
"""
import struct
import sys

FORM_VERSION = 44
ESL_FLAG = 0x200
OURS = 0x01000000


def sub(tag, data):
    return tag.encode() + struct.pack("<H", len(data)) + data


def z(s):
    return s.encode("cp1252") + b"\0"


def record(tag, local, *subs, flags=0):
    body = b"".join(subs)
    form = 0 if local is None else OURS | local
    return tag.encode() + struct.pack("<IIIIHH", len(body), flags, form, 0, FORM_VERSION, 0) + body


def group(label, records):
    body = b"".join(records)
    return b"GRUP" + struct.pack("<I", 24 + len(body)) + label.encode() + struct.pack("<IIHH", 0, 0, FORM_VERSION, 0) + body


def wstr(t):
    return struct.pack("<H", len(t)) + t.encode()


mcm_vmad = struct.pack("<hhH", 5, 2, 1) + wstr("CrossbowLeverStamina_MCM") + b"\0" + struct.pack("<H", 0)
quests = [record("QUST", 0x800, sub("EDID", z("CLS_MCMQuest")), sub("VMAD", mcm_vmad), sub("FULL", z("Crossbow Lever Stamina")),
                 sub("DNAM", bytes.fromhex("110100ff0000000000000000")), sub("NEXT", b""), sub("ANAM", struct.pack("<I", 0)))]
groups = [("QUST", quests)]


def main(out):
    n = sum(len(r) for _, r in groups) + len(groups)
    head = record("TES4", None, sub("HEDR", struct.pack("<fII", 1.71, n, 0x801)), sub("CNAM", z("CrossbowLeverStamina")),
                  sub("SNAM", z("MCM for Crossbow Lever Stamina: pulling the Immersive Crossbow Reload lever costs stamina, firing doesn't (needs CrossbowLeverStamina.dll).")),
                  sub("MAST", z("Skyrim.esm")), sub("DATA", bytes(8)), flags=ESL_FLAG)
    with open(out, "wb") as f:
        f.write(head + b"".join(group(t, r) for t, r in groups))


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "CrossbowLeverStamina.esp")
