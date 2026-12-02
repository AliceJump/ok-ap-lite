"""Replay real upstream images and physical tracks through the compiled native DLL."""
import argparse
import ctypes as c
import gzip
import json
import math
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).parent
KINDS = ("", "monkey", "owl", "rabbit")
RESULTS = (None, "perfect", "good", "miss")


class Piece(c.Structure):
    _fields_ = [(name, c.c_double) for name in ("x", "top", "bottom", "width", "confidence")] + [("kind", c.c_uint32)]


class Observation(c.Structure):
    _fields_ = [(name, Piece) for name in ("carried", "tower", "bird")]


class Prediction(c.Structure):
    _fields_ = [(name, c.c_double) for name in ("delay", "scale", "flight", "error", "margin", "offset")]


def verify(library):
    dll = c.CDLL(str(library.resolve()))

    def fn(name, result, *args):
        func = getattr(dll, "okap_" + name)
        func.restype, func.argtypes = result, args
        return func

    pointer = c.c_void_p
    assert fn("vision_abi", c.c_int)() == 1
    create = fn("jenga_create", pointer)
    destroy = fn("jenga_destroy", None, pointer)
    reset = fn("jenga_reset", None, pointer, c.c_int)
    detect = fn("jenga_detect", c.c_int, pointer, pointer, c.c_int, c.c_int, c.c_int, c.POINTER(Observation))
    judge = fn("jenga_placement", c.c_int, pointer, pointer, c.c_int, c.c_int, c.c_int)
    cases = json.loads((ROOT / "vision.json").read_text("utf8"))
    d = create()
    assert d
    try:
        for name, expected in cases.items():
            with Image.open(ROOT / (name + ".png")) as im:
                w, h = im.size
                raw = im.convert("RGBA").tobytes("raw", "BGRA")
            reset(d,1)
            observed = Observation()
            assert detect(d,raw,w,h,w,c.byref(observed)) == bool(expected["observation"]), name
            code = judge(d,raw,w,h,w)
            assert code >= 0 and RESULTS[code] == expected["result"], (name,code)
            for key, ref in zip(("carried","tower","bird"), expected["observation"] or ()):
                actual = getattr(observed,key)
                assert KINDS[actual.kind] == ref["kind"], (name,key,actual.kind,ref)
                for attr in ("x","top","bottom","width"):
                    assert abs(getattr(actual,attr)-ref[attr]) <= 2, (name,key,attr,ref)
    finally:
        destroy(d)

    player = fn("jenga_player_create",pointer)
    free = fn("jenga_player_destroy",None,pointer)
    update = fn("jenga_player_update",c.c_int,pointer,c.POINTER(Observation),c.c_double,c.c_double,c.c_double,
                c.POINTER(Prediction),c.POINTER(c.c_double))
    mark = fn("jenga_player_release",None,pointer,c.c_double,c.POINTER(Piece))
    confirm = fn("jenga_player_confirm",None,pointer)
    checked = allowed = acknowledgments = 0
    traces = json.loads(gzip.decompress((ROOT/"motion.json.gz").read_bytes()))
    for name, frames in traces:
        session = player()
        assert session
        try:
            for i, (observed_at, now, parts, outcomes, ack) in enumerate(frames):
                observation = Observation(*(Piece(*p[:5], KINDS.index(p[5])) for p in parts)) if parts else None
                actual, scale = Prediction(), c.c_double()
                result = update(session,c.byref(observation) if observation else None,observed_at,now,.045,
                                c.byref(actual),c.byref(scale))
                def matches(outcome):
                    expected_scale, expected = outcome
                    if result != bool(expected) or not math.isclose(scale.value,expected_scale,abs_tol=.002):
                        return False
                    return not expected or all(math.isclose(getattr(actual,key),value,abs_tol=limit)
                        for (key,_),value,limit in zip(Prediction._fields_,expected,(.0002,.002,.0002,.015,.015,.015)))
                assert any(matches(outcome) for outcome in outcomes), (
                    name,i,result,scale.value,[getattr(actual,f) for f,_ in Prediction._fields_],outcomes)
                if result:
                    allowed += 1
                    assert 0 <= actual.delay <= .4 and 0 <= actual.error <= actual.margin
                    assert 150 < actual.scale < 300 and actual.flight > 0
                if ack is not None:
                    mark(session,ack,c.byref(observation.carried))
                    confirm(session)
                    acknowledgments += 1
                checked += 1
        finally:
            free(session)
    assert checked >= 900 and allowed > 0 and acknowledgments > 0
    print(f"Verified {len(cases)} Jenga images and {checked} upstream observations "
          f"across {len(traces)} tracks ({allowed} release decisions).")


if __name__ == "__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("library",type=Path)
    verify(p.parse_args().library)
