"""Temporal post-processing for the Room1 random forest. No secondary occupancy vote."""
from collections import deque
from statistics import median
import math


class RadarStability:
    def __init__(self):
        self._reset()

    def _reset(self):
        self.last = None
        self.occupied = False
        self.pending = []
        self._clear_zone()

    def _clear_zone(self):
        self.ranges = deque(maxlen=5)
        self.scores = deque(maxlen=5)
        self.zone = self.candidate = None
        self.votes = 0

    def step(self, presence, zone):
        presence = {**presence, "meta": {**presence.get("meta", {}), "stabilized": True}}
        now = presence["ts"]
        out = []
        if self.last is not None and not 0 < now - self.last <= 2.0:
            out = self.pending
            self._reset()
        self.last = now
        label = presence["label"]
        if label == "empty" and self.occupied:
            self.pending.append((presence, zone))
            if len(self.pending) <= 3:
                return out
            # A real exit starts at the first miss, not the fourth.
            out.extend(self.pending)
            self.pending = []
            self.occupied = False
            self._clear_zone()
            return out
        if label == "occupied":
            for missed, _ in self.pending:
                # Retain the forest score as evidence, without inventing a new probability.
                filled = {**missed, "label": "occupied", "confidence": None,
                          "meta": {**missed.get("meta", {}), "raw_label": "empty",
                                   "gap_filled": True, "gap_length": len(self.pending)}}
                out.append((filled, None))
            self.pending = []
            self.occupied = True
            zone = self._locate(zone)
        else:
            out.extend(self.pending)
            self.pending = []
            self.occupied = False
            self._clear_zone()
        out.append((presence, zone))
        return out

    def _locate(self, zone):
        if not zone or zone.get("label") in ("UNKNOWN", "EMPTY"):
            self._clear_zone()
            return zone
        info = dict(zone.get("meta") or {})
        scores = zone.get("scores") or {}
        sector, _, band = zone["label"].partition("_")
        if sector not in ("L", "M", "R") or band not in ("NEAR", "FAR"):
            return zone
        dist = info.get("range_m")
        threshold = info.get("r_th_m")
        if isinstance(dist, (int, float)) and math.isfinite(dist):
            self.ranges.append(dist)
            dist = median(self.ranges)
            info["range_m"] = round(dist, 2)
            if isinstance(threshold, (int, float)):
                if self.zone and abs(dist - threshold) <= 0.2:
                    band = self.zone.rsplit("_", 1)[1]
                else:
                    band = "NEAR" if dist <= threshold else "FAR"
        # Preserve calibrated classifier/track direction. Uncalibrated SNR needs
        # robust smoothing and an explicit uncertainty margin between lobes.
        weak = False
        if info.get("source") != "tracker" and all(
                isinstance(scores.get(s), (int, float)) and math.isfinite(scores[s]) for s in "LMR"):
            self.scores.append(scores)
            strength = {s: median(x[s] for x in self.scores) for s in "LMR"}
            a, b, third = sorted(strength, key=strength.get, reverse=True)
            margin = strength[a] - strength[b]
            info["sector_margin_db"] = round(margin, 3)
            weak = margin < 0.35
            sector = a
            if self.zone and self.zone.split("_")[0] in strength and strength[a] - strength[self.zone[0]] < 0.65:
                sector = self.zone[0]
            if weak:
                tied = "".join(s for s in "LMR" if s in (a, b))
                sector = tied if tied in ("LM", "MR") and strength[b] - strength[third] >= .35 else "ANY"
        proposed = sector + "_" + band
        if proposed != self.candidate:
            self.candidate, self.votes = proposed, 0
        self.votes += 1
        if self.votes >= 3 and proposed != "UNKNOWN":
            self.zone = proposed
        info.update(raw_zone=zone["label"], localization="median-hysteresis-v2")
        return {**zone, "label": self.zone or "UNKNOWN", "meta": info,
                "confidence": 0.0 if not self.zone else min(zone.get("confidence") or 0, 0.49)
                              if weak or proposed != self.zone else zone.get("confidence")}
