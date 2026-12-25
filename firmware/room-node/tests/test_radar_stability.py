from thoth.radar_stability import RadarStability
import pytest


def run(labels, scores=None, times=None):
    f = RadarStability()
    for i, label in enumerate(labels):
        p = {"label":{"1":"occupied","0":"empty","?":"unknown"}[label], "ts":times[i] if times else i*.55}
        z = {"label":"M_FAR","confidence":.8,"scores":scores[i] if scores else {},
             "meta":{"range_m":2.1,"r_th_m":1.5}}
        yield from f.step(p,z)


@pytest.mark.parametrize("n", [1,2,3,4,5])
def test_bounded_closing(n):
    results = list(run("1"+"0"*n+"1"))
    assert len(results) == n+2
    assert sum(p["label"]=="empty" for p,z in results) == (0 if n<=3 else n)
    assert sum(bool(p.get("meta",{}).get("gap_filled")) for p,z in results) == (n if n<=3 else 0)


def test_not_bridged():
    assert [p["label"] for p,z in run("00?1")] == ["empty","empty","unknown","occupied"]
    assert [p["label"] for p,z in run("10?1")] == ["occupied","empty","unknown","occupied"]
    assert [p["label"] for p,z in run("101",times=[0,.5,30])] == ["occupied","empty","occupied"]
    assert len(list(run("1000"))) == 1


def test_tie_and_motion():
    tied = [dict(L=2,M=5,R=5+.02*(-1)**i) for i in range(10)]
    move = [dict(L=9,M=3,R=2)]*7
    labels = [z["label"] for _,z in run("1"*17,tied+move)]
    assert set(labels[2:10]) == {"MR_FAR"}
    assert labels[-1] == "L_FAR"
