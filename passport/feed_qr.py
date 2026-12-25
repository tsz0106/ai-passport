#!/usr/bin/env python3
"""Living QR Experiment: nutrient feeder, LT-Code Fountain encoder, and SVG renderer.

Dependency-free Python 3 script shared by GitHub Actions and local tooling.
Strictly preserves unknown keys inside `extensions` so downstream forks stay
interoperable with the core passport protocol.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import sys
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

SCHEMA_VERSION = "0.1.0"
FOUNTAIN_K = 8
MATRIX_SIZE = 21

STAGE_NAMES = ("DORMANT", "STIRRING", "MUTATING", "AWAKE")
ECC_LABELS = ("L (7%)", "M (15%)", "Q (25%)", "H (30%)")

# Acid neon palettes (shared index semantics with hardware and web renderers)
PALETTES = (
    ("#A3FD38", "#D933FA", "#26EBFA"),
    ("#1AFAAE", "#8C40FF", "#FFD640"),
    ("#FA38A6", "#66FA40", "#38B8FF"),
    ("#E0FA2E", "#2ED9FA", "#FA5938"),
    ("#AD59FF", "#40FF73", "#FFBF47"),
)

# Deterministic nutrient deltas matching the 3x2 fluid wave physics model:
#   (d_mech, d_nonmech, d_matter, d_spectrum, d_bpm)
EVENT_PROFILES: dict[str, tuple[int, int, int, int, int]] = {
    "fork": (0, 0, 0, 0, 0),
    "commit": (4, 2, -6, 3, 4),
    "ci_green": (3, 5, -8, 12, -2),
    "hotfix": (-6, 1, 5, -15, 10),
    "pr_merge": (2, 4, -6, -4, 3),
    "audio_low": (9, -4, -5, 6, -4),
    "audio_pulse": (-4, 10, -6, 4, 8),
    "audio_organic": (2, -5, 3, -12, 2),
    "radio_scan": (-5, 9, -4, -3, 6),
}


def fnv1a_32(data: bytes) -> int:
    h = 2166136261
    for b in data:
        h ^= b
        h = (h * 16777619) & 0xFFFFFFFF
    return h


def compute_genesis_seed(identity: str) -> str:
    digest = hashlib.sha256(identity.encode("utf-8")).hexdigest().upper()
    return f"GEN-{digest[:4]}-{digest[4:8]}"


def clamp(val: int, lo: int, hi: int) -> int:
    return max(lo, min(hi, val))


def normalize_wave(mech: int, non_mech: int, matter: int) -> tuple[int, int, int]:
    """Keep each axis within [5, 90] and sum strictly to 100."""
    m = max(5, mech)
    n = max(5, non_mech)
    t = max(5, matter)
    total = m + n + t
    m_out = max(5, round(m * 100 / total))
    n_out = max(5, round(n * 100 / total))
    t_out = 100 - m_out - n_out
    if t_out < 5:
        deficit = 5 - t_out
        if m_out >= n_out:
            m_out -= deficit
        else:
            n_out -= deficit
        t_out = 5
    return m_out, n_out, t_out


def stage_for_feeds(total_feeds: int) -> int:
    if total_feeds >= 10:
        return 3
    if total_feeds >= 6:
        return 2
    if total_feeds >= 3:
        return 1
    return 0


def validate_specimen(doc: dict[str, Any]) -> None:
    if not isinstance(doc, dict):
        raise ValueError("specimen root must be an object")
    required = (
        "schemaVersion",
        "genesisSeed",
        "specimenId",
        "status",
        "stage",
        "rev",
        "nutrients",
        "wave",
        "spectrum",
        "morphology",
        "history",
        "extensions",
    )
    for key in required:
        if key not in doc:
            raise ValueError(f"missing required field: {key}")
    if doc["schemaVersion"] != SCHEMA_VERSION:
        raise ValueError(f"unsupported schemaVersion: {doc['schemaVersion']}")
    wave = doc["wave"]
    w_sum = int(wave["mechanical"]) + int(wave["nonMechanical"]) + int(wave["matter"])
    if w_sum != 100:
        raise ValueError(f"wave components must sum to 100 (got {w_sum})")
    if not (-100 <= int(doc["spectrum"]) <= 100):
        raise ValueError("spectrum out of [-100, 100]")
    layers = doc["morphology"]["layers"]
    if len(layers) != 5 or any(not (0 <= int(v) <= 3) for v in layers):
        raise ValueError("morphology.layers must contain 5 integers in 0..3")
    if not isinstance(doc["extensions"], dict):
        raise ValueError("extensions must be an object")


def build_compact_dna(doc: dict[str, Any]) -> str:
    """Compact wire representation shared by Fountain Code frames and hardware."""
    w = doc["wave"]
    m = doc["morphology"]
    ext_keys = sorted(doc.get("extensions", {}).keys())[:4]
    payload: dict[str, Any] = {
        "v": doc["schemaVersion"],
        "id": doc["specimenId"],
        "seed": doc["genesisSeed"],
        "st": doc["stage"],
        "w": [w["mechanical"], w["nonMechanical"], w["matter"]],
        "sp": doc["spectrum"],
        "l5": m["layers"],
        "pal": m["palette"],
        "hm": m["harmonics"],
        "rev": doc["rev"],
    }
    if ext_keys:
        payload["ext"] = ext_keys
    return json.dumps(payload, separators=(",", ":"), sort_keys=True)


def split_fountain_chunks(payload: bytes, k: int = FOUNTAIN_K) -> tuple[list[bytes], int]:
    """Split payload into K equal-sized zero-padded chunks."""
    if not payload:
        payload = b"{}"
    chunk_len = (len(payload) + k - 1) // k
    padded = payload.ljust(chunk_len * k, b"\x00")
    chunks = [padded[i * chunk_len : (i + 1) * chunk_len] for i in range(k)]
    return chunks, len(payload)


def deterministic_droplet_mask(seed_int: int, seq: int, k: int = FOUNTAIN_K) -> int:
    """Generate a soliton-like bitmask (degree 1..3) that guarantees peelability."""
    # Guarantee early singleton coverage across every 12-frame cycle so short
    # optical bursts always peel cleanly even with 25% dropped frames.
    slot = seq % 12
    if slot < k:
        return 1 << ((slot + seed_int) % k)
    x = ((seed_int ^ (seq * 2654435761)) & 0xFFFFFFFF) or 1
    deg = 2 if (slot % 3 != 0) else 3
    mask = 0
    picked = 0
    while picked < deg:
        x = (x * 1664525 + 1013904223) & 0xFFFFFFFF
        bit = (x >> 16) % k
        if not (mask & (1 << bit)):
            mask |= 1 << bit
            picked += 1
    return mask


def encode_droplet(chunks: list[bytes], mask: int, seq: int) -> bytes:
    """Pack [mask, seq_lo, xor_payload...] matching the C firmware wire layout."""
    chunk_len = len(chunks[0])
    out = bytearray(2 + chunk_len)
    out[0] = mask & 0xFF
    out[1] = seq & 0xFF
    for bit, ch in enumerate(chunks):
        if mask & (1 << bit):
            for j in range(chunk_len):
                out[2 + j] ^= ch[j]
    return bytes(out)


def decode_fountain_droplets(
    droplets: list[bytes], total_len: int, k: int = FOUNTAIN_K
) -> bytes | None:
    """Real XOR peeling decoder for host testing and optical verification."""
    solved: list[bytearray | None] = [None] * k
    equations: list[tuple[int, bytearray]] = []

    for pkt in droplets:
        if len(pkt) < 3:
            continue
        mask = pkt[0]
        data = bytearray(pkt[2:])
        for b in range(k):
            if (mask & (1 << b)) and solved[b] is not None:
                mask ^= 1 << b
                sb = solved[b]
                assert sb is not None
                for j in range(len(data)):
                    data[j] ^= sb[j]
        if mask != 0:
            equations.append((mask, data))

        progress = True
        while progress:
            progress = False
            next_eqs: list[tuple[int, bytearray]] = []
            for eq_mask, eq_data in equations:
                for b in range(k):
                    if (eq_mask & (1 << b)) and solved[b] is not None:
                        eq_mask ^= 1 << b
                        sb = solved[b]
                        assert sb is not None
                        for j in range(len(eq_data)):
                            eq_data[j] ^= sb[j]
                if eq_mask == 0:
                    continue
                if (eq_mask & (eq_mask - 1)) == 0:
                    bit = eq_mask.bit_length() - 1
                    solved[bit] = eq_data
                    progress = True
                else:
                    next_eqs.append((eq_mask, eq_data))
            equations = next_eqs

        if all(chunk is not None for chunk in solved):
            merged = b"".join(bytes(c) for c in solved if c is not None)
            return merged[:total_len]
    return None


def feed_specimen(
    doc: dict[str, Any],
    event: str,
    *,
    repo: str = "",
    actor: str = "",
    commit_msg: str = "",
    hour_utc: int | None = None,
    now_iso: str | None = None,
) -> dict[str, Any]:
    """Apply one nutrient feed to a specimen dict without touching extensions."""
    validate_specimen(doc)

    # Preserve extensions reference/content untouched
    extensions = dict(doc["extensions"])

    # Auto-bind Genesis Seed when a new fork feeds for the first time
    if repo and repo != doc["history"].get("originFork"):
        doc["history"]["originFork"] = repo
        new_seed = compute_genesis_seed(repo)
        doc["genesisSeed"] = new_seed
        doc["specimenId"] = f"QR-{new_seed[-4:]}"

    effective_event = event
    if event == "commit":
        lower_msg = commit_msg.lower()
        is_late_night = hour_utc is not None and (hour_utc >= 22 or hour_utc <= 5)
        if is_late_night or any(tok in lower_msg for tok in ("hotfix", "wip", "hack", "experiment")):
            effective_event = "hotfix"
        elif any(tok in lower_msg for tok in ("refactor", "ci", "lint", "test", "chore")):
            effective_event = "ci_green"

    if effective_event not in EVENT_PROFILES:
        raise ValueError(f"unknown event profile: {effective_event}")

    d_mech, d_non, d_mat, d_spec, d_bpm = EVENT_PROFILES[effective_event]
    nutrients = doc["nutrients"]

    if effective_event != "fork":
        nutrients["totalFeeds"] += 1
    if effective_event == "commit":
        nutrients["commits"] += 1
    elif effective_event == "ci_green":
        nutrients["ciGreen"] += 1
    elif effective_event == "hotfix":
        nutrients["lateNightFixes"] += 1
    elif effective_event == "pr_merge":
        nutrients["mergedPrs"] += 1
    elif effective_event.startswith("audio_"):
        nutrients["audioFeeds"] += 1
    elif effective_event == "radio_scan":
        nutrients["radioScans"] += 1

    nutrients["bpm"] = clamp(int(nutrients["bpm"]) + d_bpm, 52, 172)

    w = doc["wave"]
    nm, nn, nt = normalize_wave(
        int(w["mechanical"]) + d_mech,
        int(w["nonMechanical"]) + d_non,
        int(w["matter"]) + d_mat,
    )
    w["mechanical"] = nm
    w["nonMechanical"] = nn
    w["matter"] = nt

    doc["spectrum"] = clamp(int(doc["spectrum"]) + d_spec, -100, 100)
    doc["rev"] = int(doc["rev"]) + 1

    stage = stage_for_feeds(int(nutrients["totalFeeds"]))
    doc["stage"] = stage
    doc["status"] = STAGE_NAMES[stage]

    # Deterministic morphology evolution driven by seed + rev + spectrum
    morph = doc["morphology"]
    seed_val = fnv1a_32(f"{doc['genesisSeed']}:{doc['rev']}:{effective_event}".encode("utf-8"))
    if stage >= 1 and nutrients["totalFeeds"] % 2 == 0:
        layer_idx = seed_val % 5
        morph["layers"][layer_idx] = (morph["layers"][layer_idx] + 1) % 4
    if stage >= 2:
        morph["palette"] = (fnv1a_32(doc["genesisSeed"].encode("utf-8")) + abs(doc["spectrum"]) // 25) % len(PALETTES)
        morph["harmonics"] = [3 + (nm % 5), 2 + (nt % 5)]

    trail = list(doc["history"].get("resonanceTrail", []))
    if effective_event == "pr_merge" and actor:
        tag = f"PR:{hashlib.sha256(actor.encode('utf-8')).hexdigest()[:6].upper()}"
        if tag not in trail:
            trail.append(tag)
            trail = trail[-16:]
    doc["history"]["resonanceTrail"] = trail
    doc["history"]["lastFeedIso"] = now_iso or datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    doc["extensions"] = extensions
    validate_specimen(doc)
    return doc


def is_finder_area(x: int, y: int, n: int = MATRIX_SIZE) -> bool:
    if x < 7 and y < 7:
        return True
    if x >= n - 7 and y < 7:
        return True
    if x < 7 and y >= n - 7:
        return True
    return False


def finder_module_on(lx: int, ly: int) -> bool:
    border = lx == 0 or lx == 6 or ly == 0 or ly == 6
    inner = 2 <= lx <= 4 and 2 <= ly <= 4
    return border or inner


def matrix_bits_from_bytes(stream: bytes, n: int = MATRIX_SIZE) -> list[list[int]]:
    """Map stream bytes onto the 21x21 non-finder cells."""
    grid = [[0] * n for _ in range(n)]
    for gy, gx in ((0, 0), (0, n - 7), (n - 7, 0)):
        for ly in range(7):
            for lx in range(7):
                grid[gy + ly][gx + lx] = 2 if finder_module_on(lx, ly) else 0
    bit_idx = 0
    slen = max(1, len(stream))
    for y in range(n):
        for x in range(n):
            if is_finder_area(x, y, n):
                continue
            b = stream[(bit_idx >> 3) % slen]
            if (b >> (bit_idx & 7)) & 1:
                grid[y][x] = 1
            bit_idx += 1
    return grid


def render_living_qr_svg(doc: dict[str, Any]) -> str:
    """Render a self-contained GitHub-safe SVG (static -> breathing -> Fountain Code)."""
    validate_specimen(doc)
    stage = int(doc["stage"])
    status = doc["status"]
    dna = build_compact_dna(doc).encode("utf-8")
    dna_hash = f"{fnv1a_32(dna):08X}"[:6]
    chunks, _ = split_fountain_chunks(dna, FOUNTAIN_K)
    seed_int = fnv1a_32(doc["genesisSeed"].encode("utf-8"))
    pal = PALETTES[int(doc["morphology"]["palette"]) % len(PALETTES)]

    cell = 9
    pad = 16
    qr_px = MATRIX_SIZE * cell
    width = 480
    height = 256
    qx = 22
    qy = 22

    # Dormant stage is stark clinical monochrome; later stages bleed acid telemetry
    is_dormant = stage == 0
    bg_outer = "#090B0E" if not is_dormant else "#111317"
    qr_bg = "#FFFFFF" if is_dormant else "#050608"
    finder_col = "#111111" if is_dormant else pal[0]
    border_col = "#2A2F38" if is_dormant else pal[0]

    header_banner = (
        "[STATUS: STATIC / DORMANT]"
        if stage == 0
        else (
            "[STATUS: STIRRING / SIGNAL DETECTED]"
            if stage == 1
            else (
                "[STATUS: MUTATING // bi-bi...]"
                if stage == 2
                else "[ENTITY AWAKE -- SCAN TO EXTRACT]"
            )
        )
    )

    lines: list[str] = [
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" viewBox="0 0 {width} {height}" role="img" aria-label="Living QR Specimen {doc["specimenId"]}">',
        "  <defs>",
        '    <style>',
        '      .mono { font-family: ui-monospace, SFMono-Regular, Menlo, Consolas, monospace; }',
        "    </style>",
        "  </defs>",
        f'  <rect x="0" y="0" width="{width}" height="{height}" rx="14" fill="{bg_outer}" stroke="{border_col}" stroke-width="1.5"/>',
        f'  <rect x="{qx - 8}" y="{qy - 8}" width="{qr_px + 16}" height="{qr_px + 16}" rx="10" fill="{qr_bg}" stroke="#232830" stroke-width="1"/>',
    ]

    if stage < 3:
        # Single matrix frame: completely frozen at stage 0, gently breathing at stages 1-2
        stream = encode_droplet(chunks, 0xFF, doc["rev"])
        grid = matrix_bits_from_bytes(stream)
        for y in range(MATRIX_SIZE):
            for x in range(MATRIX_SIZE):
                v = grid[y][x]
                if not v:
                    continue
                rx = qx + x * cell
                ry = qy + y * cell
                if v == 2:
                    fill = finder_col
                elif is_dormant:
                    fill = "#111111"
                elif stage == 1:
                    fill = "#E5E7EB" if (x + y) % 5 != 0 else pal[0]
                else:
                    fill = pal[(x + y + doc["rev"]) % 3]
                if stage in (1, 2) and v == 1 and (x * 7 + y * 13) % 5 == 0:
                    dur = f"{1.8 + ((x + y) % 4) * 0.45:.2f}s"
                    lines.append(
                        f'  <rect x="{rx}" y="{ry}" width="{cell - 1}" height="{cell - 1}" fill="{fill}">'
                        f'<animate attributeName="opacity" values="1;0.25;1" dur="{dur}" repeatCount="indefinite"/>'
                        "</rect>"
                    )
                else:
                    lines.append(
                        f'  <rect x="{rx}" y="{ry}" width="{cell - 1}" height="{cell - 1}" fill="{fill}"/>'
                    )
    else:
        # Stage 3: Animated 8-frame LT-Code Fountain Stream (SMIL discrete frames, GitHub-safe)
        frame_count = 8
        cycle_sec = 4.0
        for f_idx in range(frame_count):
            seq = doc["rev"] * 8 + f_idx
            mask = deterministic_droplet_mask(seed_int, seq, FOUNTAIN_K)
            pkt = encode_droplet(chunks, mask, seq)
            grid = matrix_bits_from_bytes(pkt)
            vals = ";".join("1" if i == f_idx else "0" for i in range(frame_count))
            lines.append(f'  <g opacity="{1 if f_idx == 0 else 0}">')
            lines.append(
                f'    <animate attributeName="opacity" values="{vals}" dur="{cycle_sec:.1f}s" calcMode="discrete" repeatCount="indefinite"/>'
            )
            for y in range(MATRIX_SIZE):
                for x in range(MATRIX_SIZE):
                    v = grid[y][x]
                    if not v:
                        continue
                    rx = qx + x * cell
                    ry = qy + y * cell
                    fill = finder_col if v == 2 else pal[(x + y + f_idx) % 3]
                    lines.append(
                        f'    <rect x="{rx}" y="{ry}" width="{cell - 1}" height="{cell - 1}" fill="{fill}"/>'
                    )
            lines.append("  </g>")

    # Right-side technical telemetry panel (strictly neutral lab/experiment tone)
    tx = qx + qr_px + 26
    w = doc["wave"]
    n = doc["nutrients"]
    l5 = "".join(str(v) for v in doc["morphology"]["layers"])
    accent = "#9CA3AF" if is_dormant else pal[0]
    spec_sign = "+" if doc["spectrum"] >= 0 else ""

    lines.extend(
        [
            f'  <text x="{tx}" y="38" class="mono" font-size="10" fill="{accent}" font-weight="600">{header_banner}</text>',
            f'  <text x="{tx}" y="60" class="mono" font-size="14" fill="#F3F4F6" font-weight="700">{doc["specimenId"]}  REV #{doc["rev"]:02d}</text>',
            f'  <text x="{tx}" y="78" class="mono" font-size="10" fill="#9CA3AF">SEED: {doc["genesisSeed"]}</text>',
            f'  <text x="{tx}" y="94" class="mono" font-size="10" fill="#9CA3AF">ECC : {ECC_LABELS[stage]} · HASH #{dna_hash}</text>',
            f'  <line x1="{tx}" y1="106" x2="{width - pad}" y2="106" stroke="#232830" stroke-width="1"/>',
            f'  <text x="{tx}" y="124" class="mono" font-size="10" fill="#D1D5DB">FEEDS   : {n["totalFeeds"]:02d} / 10   BPM: {n["bpm"]}</text>',
            f'  <text x="{tx}" y="142" class="mono" font-size="10" fill="#D1D5DB">WAVE    : M{w["mechanical"]:02d} N{w["nonMechanical"]:02d} T{w["matter"]:02d}</text>',
            f'  <text x="{tx}" y="160" class="mono" font-size="10" fill="#D1D5DB">DRIFT   : {spec_sign}{doc["spectrum"]}%  5L[{l5}]</text>',
            f'  <text x="{tx}" y="178" class="mono" font-size="10" fill="#9CA3AF">COMMITS : {n["commits"]}  CI:{n["ciGreen"]}  FIX:{n["lateNightFixes"]}  PR:{n["mergedPrs"]}</text>',
            f'  <line x1="{tx}" y1="192" x2="{width - pad}" y2="192" stroke="#232830" stroke-width="1"/>',
            f'  <text x="{tx}" y="212" class="mono" font-size="10" fill="{accent}">{"STREAM: LT-CODE K=8 ACTIVE" if stage == 3 else "FEED WITH COMMITS / AUDIO / WIFI"}</text>',
            f'  <text x="{tx}" y="230" class="mono" font-size="9" fill="#6B7280">SCHEMA v{doc["schemaVersion"]} · LIVING QR PASSPORT</text>',
            "</svg>",
            "",
        ]
    )
    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Feed and render the Living QR Passport specimen.")
    parser.add_argument("--specimen", type=Path, default=Path("passport/specimen.json"))
    parser.add_argument("--svg", type=Path, default=Path("passport/living-qr.svg"))
    parser.add_argument(
        "--event",
        choices=tuple(EVENT_PROFILES.keys()),
        default="commit",
        help="Nutrient event type to apply.",
    )
    parser.add_argument("--repo", default="", help="Repository slug (owner/name) for fork genesis binding.")
    parser.add_argument("--actor", default="", help="Actor handle (hashed on PR merge).")
    parser.add_argument("--commit-msg", default="", help="Commit message for automatic nutrient classification.")
    parser.add_argument("--hour-utc", type=int, default=None, help="Override UTC hour (0-23).")
    parser.add_argument("--render-only", action="store_true", help="Validate and re-render SVG without mutating state.")
    args = parser.parse_args(argv)

    doc = json.loads(args.specimen.read_text(encoding="utf-8"))
    validate_specimen(doc)

    if not args.render_only:
        hour = args.hour_utc if args.hour_utc is not None else datetime.now(timezone.utc).hour
        doc = feed_specimen(
            doc,
            args.event,
            repo=args.repo,
            actor=args.actor,
            commit_msg=args.commit_msg,
            hour_utc=hour,
        )
        args.specimen.write_text(json.dumps(doc, indent=2) + "\n", encoding="utf-8")

    svg = render_living_qr_svg(doc)
    args.svg.write_text(svg, encoding="utf-8")
    print(
        f"Living QR updated: {doc['specimenId']} status={doc['status']} "
        f"stage={doc['stage']} rev={doc['rev']} feeds={doc['nutrients']['totalFeeds']}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
