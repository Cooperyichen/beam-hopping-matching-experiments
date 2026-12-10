"""Replay the equal-input GEO8 forced-crossing experiment."""
import csv
from collections import Counter, defaultdict
from itertools import combinations, permutations
from pathlib import Path
import sys

root = Path(sys.argv[1])
allowed = defaultdict(set)
for line in (root / "fixtures/geo8-exclusive-cell1.txt").read_text().splitlines():
    beam, frequency = map(int, line.split())
    allowed[beam].add(frequency)

def rows(run, name):
    with (run / name).open() as f:
        for row in csv.DictReader(f):
            yield {k: int(v) for k, v in row.items()}

def check(mode):
    run = root / "runs" / ("geo8-witness-01-" + mode)
    assert (run / "exit-status.txt").read_text().strip() == "0"
    cycles = defaultdict(dict)
    for row in rows(run, "resource-cycles.csv"):
        cycles[row["boundary_ns"]][row["beam"]] = row
    times = sorted(cycles)
    assert times == list(range(0, 1500000001, 15000000))
    slots = defaultdict(dict)
    for row in rows(run, "active-slots.csv"):
        slots[row["start_ns"]][row["beam"]] = row["carrier"]
    home = {b:r["carrier"] for b,r in cycles[0].items()}
    compat = allowed if mode == "global-deficit" else {b:{c} for b,c in home.items()}
    feasible = [pair for pair in combinations(home, 2) if any(
        all(c in compat[b] for b,c in zip(pair, cs)) for cs in permutations((1,2)))]
    demand = []
    for start,end in zip(times,times[1:]):
        count = Counter()
        score = {b:r["debt_after_bits"]*r["planned_bits_per_slot"] for b,r in cycles[start].items()}
        optimum = max(sum(score[b] for b in pair) for pair in feasible)
        for tick in range(start,end,1000000):
            active = slots[tick]
            assert len(active) == len(set(active.values())) == 2
            assert all(c in compat[b] for b,c in active.items())
            assert sum(score[b] for b in active) == optimum
            count.update(active.keys())
        for b,r in sorted(cycles[end].items()):
            assert r["capacity_bits"] == count[b]*cycles[start][b]["planned_bits_per_slot"]
            assert r["debt_before_bits"] == cycles[start][b]["debt_after_bits"]
            assert r["debt_after_bits"] == max(0,r["debt_before_bits"]+r["arrivals_bits"]-r["capacity_bits"])
            demand.append(r["arrivals_bits"])
    carriers = defaultdict(set)
    events = []
    for r in rows(run,"usr-frames.csv"):
        t,end,b,c = (r[k] for k in ("start_ns","end_ns","beam","carrier"))
        if t >= times[-1]: continue
        slot = t//1000000*1000000
        assert slots[slot][b] == c and t < end <= slot+1000000
        carriers[b].add(c)
        events.extend(((t,1,c),(end,-1,c)))
    live=set()
    peak=0
    for t,delta,c in sorted(events):
        if delta<0: live.remove(c)
        else:
            assert c not in live
            live.add(c)
            peak=max(peak,len(live))
    assert peak==2
    rx=sum(1 for r in rows(run,"application-rx.csv") if r["beam"]==1 and r["rx_ns"]<times[-1])
    assert rx>0
    if mode=="global-deficit":
        assert home[1]==1 and carriers[1]=={2}
        assert any(len(cs)>1 for cs in carriers.values())
    print(mode,"frames",len(events)//2,"cell1_carriers",carriers[1],"cell1_datagrams",rx,"switching_cells",sum(len(cs)>1 for cs in carriers.values()),"peak",peak)
    return demand
assert check("deficit") == check("global-deficit")
