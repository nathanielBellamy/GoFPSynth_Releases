#!/usr/bin/env python3
"""Generate src/platform/fm1/fm1_factory.inc: a curated 24-voice DX7 factory bank.

Extracts 24 distinct voices (keys, organs, basses, pads, strings, choir, leads,
brass, wind, guitars, bells/mallets) from FM1 Open's 128-voice V15 bank
(third_party/fm1_open/app/fm_factory.inc) and packs them using optimal LZ in the
exact token format decoded by app/fm_factory.c (~8.6 KB flash savings).
"""
import hashlib
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SRC = ROOT / "third_party/fm1_open/app/fm_factory.inc"
DST = ROOT / "src/platform/fm1/fm1_factory.inc"

# 24 curated indices into FM1 Open's 128-voice V15 bank (0-based):
#   Keys / Piano (3), Organ (2), Bass (4), Pads (3), Strings & Choir (2),
#   Leads (3), Brass & Wind (2), Guitar (2), Bells / Mallets / Texture (3).
CURATED = [
    # Keys / Piano
    0,    # PIANO 1    (alg 5)
    4,    # PIANO 2    (alg 5)
    8,    # PIANO3     (alg 6)
    # Organ
    1,    # ORGAN 1    (alg 32)
    17,   # ORGAN 5    (alg 29)
    # Bass
    34,   # BASS 1     (alg 16)
    58,   # BASS 7     (alg 5)
    35,   # SYN BASS1  (alg 17)
    51,   # SYN BASS5  (alg 5)
    # Pads
    3,    # SYN PAD 1  (alg 15)
    19,   # SYN PAD 5  (alg 9)
    31,   # SYN PAD 8  (alg 2)
    # Strings & Choir
    94,   # STRING 8   (alg 2)
    79,   # VOICE 4    (alg 5)
    # Leads
    2,    # SYN LEAD 1 (alg 5)
    6,    # SYN LEAD 2 (alg 22)
    30,   # SYN LEAD 8 (alg 3)
    # Brass & Wind
    68,   # BRASS 2    (alg 5)
    65,   # WOODWIND 1 (alg 3)
    # Guitar
    60,   # GUITAR 8   (alg 12)
    37,   # DS GUITAR2 (alg 4)
    # Bells / Mallets / Texture
    120,  # TUB BELLS  (alg 5)
    118,  # GAMALONG   (alg 12)
    124,  # ECHO       (alg 6)
]


def lz_decode(packed: list[int]) -> bytes:
    out = bytearray()
    at = 0
    while at < len(packed):
        tok = packed[at]
        at += 1
        if tok < 128:
            out.append(tok)
        else:
            low = packed[at]
            at += 1
            dist = low & 127
            if low & 128:
                dist |= packed[at] << 7
                at += 1
            assert 0 < dist <= len(out), f"invalid LZ distance {dist} at {len(out)}"
            for _ in range(tok - 128 + 3):
                out.append(out[-dist])
    return bytes(out)


def lz_encode_optimal(raw: bytes) -> list[int]:
    """Exact minimum-length encoding for app/fm_factory.c's LZ77 decoder."""
    n = len(raw)
    inf = 10**9
    dp = [inf] * (n + 1)
    choice: list[tuple[int, tuple[int, ...]] | None] = [None] * (n + 1)
    dp[0] = 0
    for i in range(n):
        b0 = raw[i]
        assert b0 < 128, f"non-7bit VMEM byte {b0} at {i}"
        if dp[i] + 1 < dp[i + 1]:
            dp[i + 1] = dp[i] + 1
            choice[i + 1] = (i, (b0,))
        best_short = (0, 0)  # (len, dist) for 1-byte dist (< 128)
        best_long = (0, 0)   # (len, dist) for 2-byte dist (128..16383)
        for j in range(i):
            if raw[j] != b0:
                continue
            dist = i - j
            if dist > 16383:
                continue
            l = 1
            while l < 130 and i + l < n and raw[j + l] == raw[i + l]:
                l += 1
            if l >= 3:
                if dist < 128:
                    if l > best_short[0]:
                        best_short = (l, dist)
                elif l > best_long[0]:
                    best_long = (l, dist)
        for (ml, md), cost in ((best_short, 2), (best_long, 3)):
            if ml >= 3:
                for l in range(3, ml + 1):
                    if dp[i] + cost < dp[i + l]:
                        dp[i + l] = dp[i] + cost
                        if md < 128:
                            tok = (128 + l - 3, md)
                        else:
                            tok = (128 + l - 3, (md & 127) | 128, md >> 7)
                        choice[i + l] = (i, tok)
    tokens: list[tuple[int, ...]] = []
    cur = n
    while cur > 0:
        prev, tok = choice[cur]  # type: ignore[misc]
        tokens.append(tok)
        cur = prev
    tokens.reverse()
    return [b for tok in tokens for b in tok]


def main() -> int:
    txt = SRC.read_text(encoding="utf-8")
    body = txt.split("{", 1)[1].split("}", 1)[0]
    src_packed = [int(x, 0) for x in re.findall(r"0x[0-9a-fA-F]+|\b\d+\b", body)]
    src_raw = lz_decode(src_packed)
    assert len(src_raw) == 128 * 128, f"expected 16384 VMEM bytes, got {len(src_raw)}"

    patches = [src_raw[i * 128 : (i + 1) * 128] for i in range(128)]
    selected = [patches[i] for i in CURATED]
    raw = b"".join(selected)
    packed = lz_encode_optimal(raw)
    assert lz_decode(packed) == raw, "round-trip LZ verification failed"

    names = []
    for n, idx in enumerate(CURATED, 1):
        name = patches[idx][118:128].decode("ascii").strip()
        names.append(f" *   {n:2d}. {name:<10s} (V15 #{idx + 1:3d})")

    lines = [
        "    " + ",".join(str(b) for b in packed[i : i + 24]) + ","
        for i in range(0, len(packed), 24)
    ]
    digest = hashlib.sha256(raw).hexdigest()
    content = (
        "/* SPDX-License-Identifier: Apache-2.0\n"
        f" * Curated {len(CURATED)}-voice subset of M-VAVE original V15 factory DX7 bank (flash budget).\n"
        " * Regenerate: python3 tools/gen_fm1_factory.py\n"
        f" * VMEM SHA-256: {digest}\n"
        " * Source and license: third_party/fm1_open/THIRD_PARTY.md (FM-1_015.fwsc).\n"
        " *\n"
        " * Voices:\n"
        + "\n".join(names)
        + "\n */\n"
        f"#define FM1_FM_FACTORY_BANK {len(CURATED)}U\n"
        "static const uint8_t factory_packed[] = {\n"
        + "\n".join(lines)
        + "\n};\n"
    )

    if "--check" in sys.argv:
        assert DST.read_text(encoding="utf-8") == content, f"{DST} is out of date"
    else:
        DST.write_text(content, encoding="utf-8")

    saved = len(src_packed) - len(packed)
    print(
        f"Generated {DST.relative_to(ROOT)}: {len(CURATED)} voices, "
        f"{len(raw)} VMEM bytes, {len(packed)} packed bytes "
        f"(saved {saved} bytes vs {len(src_packed)})."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
