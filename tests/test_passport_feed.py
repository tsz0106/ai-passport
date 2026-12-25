#!/usr/bin/env python3
"""Host unit tests for passport/feed_qr.py, schema invariants, and Living QR SVG."""

from __future__ import annotations

import copy
import json
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "passport"))

import feed_qr  # noqa: E402


class PassportFeedTest(unittest.TestCase):
    def setUp(self) -> None:
        self.base_doc = json.loads((ROOT / "passport" / "specimen.json").read_text(encoding="utf-8"))

    def test_repo_specimen_and_svg_are_valid(self) -> None:
        feed_qr.validate_specimen(self.base_doc)
        svg = (ROOT / "passport" / "living-qr.svg").read_text(encoding="utf-8")
        self.assertIn("<svg", svg)
        self.assertIn(self.base_doc["specimenId"], svg)
        # Enforce Phase 1A hidden hook: no spoilers in the living QR surface
        lowered = svg.lower()
        for forbidden in ("ziri", "harmonic", "声灵", "聲靈", "和鸣", "和鳴"):
            self.assertNotIn(forbidden, lowered)

    def test_extensions_preserved_verbatim_across_feeds(self) -> None:
        doc = copy.deepcopy(self.base_doc)
        doc["extensions"] = {
            "indie-fork-alpha": {"customBadge": "night-owl", "score": 42},
            "customFlag": True,
        }
        for ev in ("commit", "ci_green", "hotfix", "pr_merge"):
            doc = feed_qr.feed_specimen(doc, ev, actor="alice", hour_utc=2, now_iso="2026-12-25T02:00:00Z")
        self.assertEqual(
            doc["extensions"],
            {
                "indie-fork-alpha": {"customBadge": "night-owl", "score": 42},
                "customFlag": True,
            },
        )
        self.assertIn("PR:", doc["history"]["resonanceTrail"][0])

    def test_fork_auto_binds_deterministic_genesis_seed(self) -> None:
        doc = copy.deepcopy(self.base_doc)
        doc = feed_qr.feed_specimen(doc, "commit", repo="alice/living-qr-fork", now_iso="2026-12-25T10:00:00Z")
        expected_seed = feed_qr.compute_genesis_seed("alice/living-qr-fork")
        self.assertEqual(doc["genesisSeed"], expected_seed)
        self.assertEqual(doc["specimenId"], f"QR-{expected_seed[-4:]}")

    def test_full_awakening_arc_and_svg_fountain_stream(self) -> None:
        doc = copy.deepcopy(self.base_doc)
        svg0 = feed_qr.render_living_qr_svg(doc)
        self.assertIn("STATIC / DORMANT", svg0)
        self.assertNotIn("<animate", svg0)

        for i in range(10):
            ev = "hotfix" if i % 3 == 0 else ("ci_green" if i % 3 == 1 else "commit")
            doc = feed_qr.feed_specimen(doc, ev, hour_utc=14, now_iso="2026-12-25T14:00:00Z")
            w = doc["wave"]
            self.assertEqual(w["mechanical"] + w["nonMechanical"] + w["matter"], 100)

        self.assertEqual(doc["stage"], 3)
        self.assertEqual(doc["status"], "AWAKE")

        svg3 = feed_qr.render_living_qr_svg(doc)
        self.assertIn("ENTITY AWAKE", svg3)
        self.assertIn('calcMode="discrete"', svg3)
        self.assertIn("LT-CODE K=8 ACTIVE", svg3)

    def test_fountain_lossy_peeling_roundtrip(self) -> None:
        doc = copy.deepcopy(self.base_doc)
        for _ in range(10):
            doc = feed_qr.feed_specimen(doc, "commit", hour_utc=12, now_iso="2026-12-25T12:00:00Z")
        payload = feed_qr.build_compact_dna(doc).encode("utf-8")
        chunks, total_len = feed_qr.split_fountain_chunks(payload)
        seed_int = feed_qr.fnv1a_32(doc["genesisSeed"].encode("utf-8"))

        # Drop 25% of droplets and start mid-stream
        droplets = []
        for seq in range(5, 60):
            if seq % 4 == 0:
                continue
            mask = feed_qr.deterministic_droplet_mask(seed_int, seq)
            droplets.append(feed_qr.encode_droplet(chunks, mask, seq))

        recovered = feed_qr.decode_fountain_droplets(droplets, total_len)
        self.assertEqual(recovered, payload)


if __name__ == "__main__":
    unittest.main()
