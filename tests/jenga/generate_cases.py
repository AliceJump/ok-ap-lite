"""Regenerate regression data from longer-sausage/ok-ap (be97f3f and its test images).

This is a maintainer tool. Running the resulting regression only requires the
repository's regular build-time Python environment.
"""
import argparse
import gzip
import json
import math
import sys
from dataclasses import replace
from pathlib import Path

import cv2


def snapshot(source, destination):
    sys.path.insert(0, str(source.resolve()))
    from src.image.jenga_detector import JengaDetector, JengaObservation, JengaPiece
    from src.tasks.trigger.auto_jenga_task import JengaPlayer

    folder = source / "tests/fixtures/jenga"
    image_names = ("start", "forest_jp_retry", "complete", "verified_monkey_before_release",
                   "verified_monkey_railing_rabbit", "result_perfect", "result_good", "result_miss")
    destination.mkdir(parents=True, exist_ok=True)
    cases = {}
    for name in image_names:
        frame = cv2.resize(cv2.imread(str(folder / (name + ".png"))), (960, 540))
        cv2.imwrite(str(destination / (name + ".png")), frame, [cv2.IMWRITE_PNG_COMPRESSION, 9])
        detector = JengaDetector()
        observed = detector.detect(frame)
        cases[name] = {
            "hud": detector.is_active(frame), "result": detector.placement_result(frame),
            "observation": [vars(p) for p in (observed.carried, observed.tower, observed.bird)] if observed else None,
        }
    (destination / "vision.json").write_text(json.dumps(cases, ensure_ascii=False, indent=2) + "\n", "utf8")

    def training(center, amp, start):
        for i in range(32):
            t = i * .11
            x = center + amp * math.sin(1.6*t)
            bottom = 390 - amp * .32 * math.sin(3.2*t)
            obs = JengaObservation(JengaPiece(x, bottom-170, bottom, 120, kind="monkey"),
                                   JengaPiece(center, 770, 940, 88, kind="monkey"),
                                   JengaPiece(x, bottom-230, bottom-170, 32))
            yield start + t, start + t + .04, obs

    def unpack(row):
        data = row.get("obs", row if "held" in row else None)
        now = row.get("now", row.get("t"))
        observed = row["observed_at"] if "observed_at" in row else now - row["age"]
        return (observed, now, JengaObservation(*(JengaPiece(**data[k]) for k in ("held", "tower", "bird")))
                 if data and data.get("bird") else None)

    def record(player, frames, actions=False, roundoff=0):
        rows = []
        released = False
        for index, (t, now, obs) in enumerate(frames):
            source = obs
            if obs and roundoff:
                # At a turning point the derivative of inverse sine is
                # singular. LAPACK, libm and image resampling can put an
                # otherwise identical solution on either side of the vertex.
                # Sample only roundoff in the *original* upstream algorithm.
                # Even 64 double ULPs here are less than 1e-9 screen pixels.
                def nearby(piece, ordinal):
                    fields = {}
                    for column, name in enumerate(("x", "top", "bottom", "width")):
                        value = getattr(piece, name)
                        bits = (roundoff * 0x45d9f3b + index * 0x85ebca6b +
                                ordinal * 0xc2b2ae35 + column * 0x27d4eb2d) & 0xffffffff
                        bits = ((bits ^ (bits >> 16)) * 0x45d9f3b) & 0xffffffff
                        fields[name] = value + ((bits % 129)-64) * math.ulp(float(value))
                    return replace(piece, **fields)
                obs = JengaObservation(*(nearby(piece, n) for n, piece in enumerate(
                    (obs.carried, obs.tower, obs.bird))))
            ready = player.update(obs, t, now, .045)
            pieces = None if not source else [[p.x, p.top, p.bottom, p.width, p.confidence, p.kind]
                                             for p in (source.carried, source.tower, source.bird)]
            scale = player.horizontal_geometry[1] / 1.25 if player.horizontal_geometry is not None else 0
            pred = player.prediction
            expected = ([pred[k] for k in ("delay", "scale", "flight_time", "landing_error", "landing_margin",
                                            "nominal_offset")] if ready else None)
            action = None
            if actions and ready and not released:
                action = now + pred["delay"] + .040
                player.mark_released(action, obs.carried)
                player.confirm_placement()
                released = True
            rows.append([t, now, pieces, float(scale), expected, action])
        return rows

    def trace(frames, actions=False):
        def player():
            return JengaPlayer(max_delay=.4, greedy_high_sway=True, greedy_release=True)
        baseline = record(player(), frames, actions)
        rows = [[t, now, pieces, [[scale, pred]], ack] for t, now, pieces, scale, pred, ack in baseline]
        if actions:
            return rows
        for variant in range(1, 33):
            for original, (_, _, _, scale, pred, _) in zip(rows, record(player(), frames, False, variant)):
                outcomes = original[3]
                def equivalent(other):
                    other_scale, other_pred = other
                    return (abs(scale-other_scale) < .0002 and bool(pred) == bool(other_pred)
                            and (not pred or all(abs(a-b) < tol for a,b,tol in zip(
                                pred,other_pred,(.00005,.0002,.00005,.005,.005,.005)))))
                if not any(equivalent(old) for old in outcomes):
                    outcomes.append([scale, pred])
        return rows

    traces = []
    for path in sorted(folder.glob("*.json")):
        data = json.loads(path.read_text("utf8"))
        sessions = data if isinstance(data, list) and "rows" in data[0] else [data]
        for index, session in enumerate(sessions):
            source_rows = session if isinstance(session, list) else session.get("rows", session.get("samples"))
            inputs = [unpack(row) for row in source_rows]
            if isinstance(session, dict) and session.get("horizontal_geometry"):
                center, amplitude = session["horizontal_geometry"]
                inputs = list(training(center, amplitude, inputs[0][0]-12)) + inputs
            traces.append([f"{path.stem}/{index}", trace(inputs)])
    trials = list(training(960,285,0)) + list(training(960,285,3.52)) + list(training(960,285,7.04))
    traces.append(["release/confirm/rearm", trace(trials, actions=True)])
    raw = json.dumps(traces, separators=(",", ":")).encode()
    (destination / "motion.json.gz").write_bytes(gzip.compress(raw, mtime=0))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("upstream", type=Path)
    opts = p.parse_args()
    cv2.setNumThreads(1)
    snapshot(opts.upstream, Path(__file__).parent)
