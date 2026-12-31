#!/usr/bin/env python3
"""Replace visible Xbox 360 mentions with PC and the title-screen Press START prompt
with Recompiled in the game's localized .loc archives.

Every replacement keeps each string's character count identical (PC replacements pad
at the end; Press START replacements center-pad around Recompiled) so serialized
object sizes and offsets inside the archive stay valid.
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import vicious

AUTOSAVE = {
    "dut": [("Xbox 360-console", "PC")],
    "eng": [("Xbox 360 console", "PC")],
    "fre": [("la console Xbox{nbsp}360", "le PC")],
    "ger": [("die Xbox{nbsp}360{nbsp}Konsole", "den PC")],
    "ita": [("la console{nbsp}Xbox 360", "il PC")],
    "rus": [("консоль Xbox{nbsp}360", "ПК")],
    "spa": [("la consola Xbox{nbsp}360", "el PC")],
}
# Also catch any other visible platform phrase variants in map loc files.
GENERIC = [
    ("Xbox{nbsp}360", "PC"),
    ("Xbox 360", "PC"),
]
# "Saving content" messages in Games/<lang>/0000000100000001.loc.
SAVING = {
    "dut": [("Zet de console niet uit", "Zet de PC niet uit")],
    "eng": [("turn off your console", "turn off your PC")],
    "fre": [("pas votre console", "pas votre PC")],
    "ita": [("spegnere la console", "spegnere il PC")],
}
# French main-menu wireless message in Maps/fre/BEB...loc.
FRE_WIRELESS = [("éteignez la console", "éteignez le PC")]
# Main-menu "Press START" prompt in Maps/<lang>/BEB370C1AF972F40.loc, all languages.
# Replaced by "Recompiled" using exact serialized-string slots (4-byte length incl. null +
# UTF-16BE + null); spaces are split left/right so the centered prompt stays centered.
PRESS_START = {
    "dut": "Druk op START",
    "eng": "Press START",
    "fre": "Appuyer sur START",
    "ger": "START drücken",
    "ita": "Premi START",
    "rus": "Нажмите START",
    "spa": "Pulsa START",
}
PRESS_START_NEW = "Recompiled"


def patch_exact_utf16_slot(raw: bytes, old: str, new: str, centered: bool = True):
    old_b = old.encode("utf-16-be")
    new_b = new.encode("utf-16-be")
    if len(new_b) > len(old_b):
        raise ValueError(f"replacement longer than source: {old!r} -> {new!r}")
    needle = struct.pack(">I", len(old) + 1) + old_b + b"\x00\x00"
    pad_chars = len(old) - len(new)
    left = pad_chars // 2 if centered else 0
    right = pad_chars - left
    replacement = (" " * left).encode("utf-16-be") + new_b + (" " * right).encode("utf-16-be")
    count = 0
    start = 0
    while True:
        i = raw.find(needle, start)
        if i < 0:
            break
        text_start = i + 4
        raw = raw[:text_start] + replacement + raw[text_start + len(old_b):]
        count += 1
        start = i + len(needle)
    return raw, count


def patch_text(raw: bytes, replacements) -> tuple[bytes, int]:
    count = 0
    for old, new in replacements:
        old_b = old.encode("utf-16-be")
        new_b = new.encode("utf-16-be")
        if len(new_b) > len(old_b):
            raise ValueError(f"replacement longer than source: {old!r} -> {new!r}")
        # Pad with spaces at the end of the string: encode the padding as part of the
        # replacement immediately is visible in the middle, so instead find the string end.
        # Here we rely on the string being zero-terminated within the fixed serialized slot.
        # Replace old with new and put the padding spaces at the string's terminating null.
        needle = old_b
        start = 0
        while True:
            i = raw.find(needle, start)
            if i < 0:
                break
            # The UTF-16BE string is followed eventually by 0x0000; find the terminator.
            j = i + len(needle)
            k = j
            while k + 1 < len(raw):
                if raw[k] == 0 and raw[k + 1] == 0:
                    break
                k += 2
            pad_chars = (len(old_b) - len(new_b)) // 2
            # Replace [i, j) with new_b, then insert spaces just before the terminator at k.
            # Since the region length is unchanged overall, keep bytes [j,k) unchanged and
            # inject pad spaces before terminator.
            segment = raw[i:j]
            assert len(segment) == len(old_b)
            # new phrase + padding spaces inserted before the terminator
            raw = raw[:i] + new_b + raw[j:k] + (" " * pad_chars).encode("utf-16-be") + raw[k:]
            count += 1
            start = i + len(new_b)
            # The raw length is unchanged, and the old phrase no longer exists at i.
    return raw, count


def main(assets_root: str, out_root: str):
    patched = 0
    for root, dirs, files in os.walk(assets_root):
        if "Maps" not in root and "LoadingScreens" not in root and "Games" not in root:
            continue
        for name in files:
            if not name.lower().endswith(".loc"):
                continue
            src = os.path.join(root, name)
            rel = os.path.relpath(src, assets_root)
            raw = vicious.unpack_archive(open(src, "rb").read())
            magic, payload = raw
            lang = os.path.basename(root).lower()
            reps = []
            if "Maps" in rel and "BEB370C1AF972F40.loc" in rel:
                reps = AUTOSAVE.get(lang, []) + GENERIC
                if lang == "fre":
                    reps = reps + FRE_WIRELESS
            elif "LoadingScreens" in rel and name == "0000000100000001.loc":
                reps = [("x360 - WorldWide / Europe", "PC - WorldWide / Europe"),
                        ("x360 - America", "PC - America")]
            elif "Games" in rel and name == "0000000100000001.loc":
                reps = SAVING.get(lang, [])
            if not reps:
                continue
            new_payload, n = patch_text(payload, reps)
            if "Maps" in rel and "BEB370C1AF972F40.loc" in rel and lang in PRESS_START:
                new_payload, n_press = patch_exact_utf16_slot(
                    new_payload, PRESS_START[lang], PRESS_START_NEW, centered=True
                )
                if n_press != 1:
                    raise RuntimeError(
                        f"{rel}: expected 1 Press START prompt, replaced {n_press}"
                    )
                n += n_press
            if n == 0:
                continue
            if len(new_payload) != len(payload):
                raise RuntimeError("payload length changed")
            packed = vicious.pack_archive(magic, new_payload)
            dst = os.path.join(out_root, rel)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            open(dst, "wb").write(packed)
            # verify decode
            m2, p2 = vicious.unpack_archive(packed)
            assert p2 == new_payload
            patched += 1
            print(f"{rel}: {n} replacement(s), {len(packed)} bytes")
    print("patched files:", patched)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
