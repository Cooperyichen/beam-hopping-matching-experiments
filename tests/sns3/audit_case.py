"""Read complete cycles and actual transmission traces from one SNS3 test case."""

import argparse
import csv
import hashlib
import json
import math
import statistics
from collections import Counter, defaultdict
from decimal import Decimal
from pathlib import Path

SLOT_NS = 1_000_000


def csv_rows(path):
    with path.open() as source:
        for row in csv.DictReader(source):
            if None in row.values():
                break
            yield {key: int(value) for key, value in row.items()}


def stats(run, pattern):
    result = {}
    for path in (run / "contrib/satellite/data/sims").rglob(pattern):
        for line in path.read_text().splitlines():
            if line.strip() and not line.lstrip().startswith(("%", "#")):
                key, value = line.split()
                number = float(value)
                if math.isfinite(number):
                    result[key] = number
    return result


def application_reception(run, cutoff):
    trace = run / "application-rx.csv"
    if not trace.exists():
        return {}, {}
    delays = defaultdict(list)
    delivered = Counter()
    for row in csv_rows(trace):
        receive, sent, beam = (row[key] for key in ("rx_ns", "tx_ns", "beam"))
        if receive < cutoff:
            assert receive >= sent >= 0 and row["datagram_bytes"] > 0
            delays[beam].append(receive - sent)
            delivered[beam] += row["datagram_bytes"]
    all_delays = sorted(value for values in delays.values() for value in values)
    if not all_delays:
        raise ValueError("Missing application receive timestamp samples")
    p95 = all_delays[math.ceil(0.95 * len(all_delays)) - 1]
    return {str(beam): statistics.mean(values) / 1e9 for beam, values in delays.items()}, {
        "timestamped_datagrams_received": len(all_delays),
        "datagram_bytes_received": sum(delivered.values()),
        "datagram_bytes_by_beam": dict(sorted(delivered.items())),
        "app_packet_weighted_mean_delay_sec": statistics.mean(all_delays) / 1e9,
        "app_packet_weighted_p95_delay_sec": p95 / 1e9,
    }


def source_generation(run, cutoff):
    path = run / "packet_generation.csv"
    samples = []
    with path.open() as handle:
        for item in csv.DictReader(handle):
            tick = int(Decimal(item["Time_s"]) * 1_000_000_000)
            if tick <= cutoff:
                samples.append((tick, int(item["Total_Packets"]), int(item["Total_Bytes"])))
    if not samples:
        return {}
    end, packets, size = samples[-1]
    canonical = json.dumps(samples, separators=(",", ":")).encode()
    return {
        "source_samples": len(samples),
        "source_sample_last_ns": end,
        "source_datagrams_at_last_sample": packets,
        "source_datagram_bytes_at_last_sample": size,
        "source_sample_series_sha256": hashlib.sha256(canonical).hexdigest(),
    }


def planned_slack(demands, configuration, horizon, cardinality):
    """Largest common extra demand in bits per cell in the fixed-carrier plan hull."""
    groups = defaultdict(float)
    reciprocals = defaultdict(float)
    for beam, demand in demands.items():
        row = configuration[beam]
        inverse = 1 / row["planned_bits_per_slot"]
        carrier = row["carrier"]
        groups[carrier] += demand * inverse
        reciprocals[carrier] += inverse
    per_carrier = [(horizon - groups[c]) / reciprocals[c] for c in groups]
    aggregate = (horizon * cardinality - sum(groups.values())) / sum(reciprocals.values())
    return min(aggregate, *per_carrier)


def audit(run, cardinality, horizon, policy):
    assert int((run / "exit-status.txt").read_text()) == 0
    cycles = defaultdict(dict)
    for row in csv_rows(run / "resource-cycles.csv"):
        boundary, beam = row["boundary_ns"], row["beam"]
        assert beam not in cycles[boundary]
        cycles[boundary][beam] = row
    boundaries = sorted(cycles)
    assert len(boundaries) > 2
    assert boundaries == list(range(0, boundaries[-1] + 1, horizon * SLOT_NS))
    beams = set(cycles[0])
    assert all(set(cycle) == beams for cycle in cycles.values())
    last = boundaries[-1]
    slots = defaultdict(dict)
    for row in csv_rows(run / "active-slots.csv"):
        tick, beam = row["start_ns"], row["beam"]
        if tick < last:
            assert beam not in slots[tick]
            slots[tick][beam] = row["carrier"]
    assert sorted(slots) == list(range(0, last, SLOT_NS))
    assert all(len(active) == cardinality == len(set(active.values())) for active in slots.values())
    margins = []
    score_gaps = []
    drift_residuals = []
    prior = {beam: 0 for beam in beams}
    previous_exposure = Counter()
    for boundary in boundaries:
        cycle = cycles[boundary]
        drift_residual = 0
        winners = defaultdict(int)
        weighted = 0
        exposure = Counter()
        for beam, row in cycle.items():
            debt, demand, capacity = (row[key] for key in ("debt_before_bits", "arrivals_bits", "capacity_bits"))
            assert debt == prior[beam]
            assert row["debt_after_bits"] == max(0, debt + demand - capacity)
            drift_residual += (row["debt_after_bits"] ** 2 - debt ** 2 - demand ** 2
                               - capacity ** 2 - 2 * debt * (demand - capacity))
            prior[beam] = row["debt_after_bits"]
            assert previous_exposure[beam] or capacity == 0
            if previous_exposure[beam]:
                margins.append(capacity - previous_exposure[beam] * row["planned_bits_per_slot"])
            score = prior[beam] * row["planned_bits_per_slot"]
            winners[row["carrier"]] = max(winners[row["carrier"]], score)
            weighted += score * row["next_slots"]
        if boundary < last:
            for tick in range(boundary, boundary + horizon * SLOT_NS, SLOT_NS):
                for beam, carrier in slots[tick].items():
                    assert carrier == cycle[beam]["carrier"]
                    exposure[beam] += 1
            assert all(exposure[beam] == row["next_slots"] for beam, row in cycle.items())
            optimum = horizon * sum(sorted(winners.values(), reverse=True)[:cardinality])
            score_gaps.append(optimum - weighted)
        previous_exposure = exposure
        if boundary != 0:
            assert drift_residual <= 0
            drift_residuals.append(drift_residual)
    if policy == "deficit":
        assert set(score_gaps) == {0}

    events = []
    frame_count = off_plan_starts = cross_boundary = 0
    used_bytes = Counter()
    for frame in csv_rows(run / "usr-frames.csv"):
        start, end = frame["start_ns"], frame["end_ns"]
        if start >= last:
            continue
        beam, carrier = frame["beam"], frame["carrier"]
        assert end > start
        frame_count += 1
        tick = start - start % SLOT_NS
        next_tick = tick + SLOT_NS
        off_plan_starts += slots[tick].get(beam) != carrier
        cross_boundary += end > next_tick
        used_bytes[beam] += frame["frame_used_bytes"]
        events.append((start, 1, carrier, beam))
        events.append((end, -1, carrier, beam))
    concurrent = Counter()
    max_live_carriers = 0
    overlap_on_same_carrier = 0
    for _, delta, carrier, _ in sorted(events):
        concurrent[carrier] += delta
        if not concurrent[carrier]:
            del concurrent[carrier]
        if delta == 1:
            overlap_on_same_carrier += concurrent[carrier] > 1
            max_live_carriers = max(max_live_carriers, len(concurrent))
    rates = stats(run, "stat-per-beam-fwd-app-throughput-scalar.txt")
    delay = stats(run, "stat-per-beam-fwd-app-delay-scalar.txt")
    app_delay, app_aggregate = application_reception(run, last)
    jitter = stats(run, "stat-per-beam-fwd-dev-jitter-scalar.txt")
    observed = [cycles[t] for t in boundaries[1:]]
    realized_slack = [
        planned_slack({b: cycle[b]["arrivals_bits"] for b in beams}, cycle, horizon, cardinality)
        for cycle in observed
    ]
    empirical_means = {b: statistics.mean(cycle[b]["arrivals_bits"] for cycle in observed)
                       for b in beams}
    arrival_digest = hashlib.sha256()
    for boundary in boundaries[1:]:
        arrivals = [(beam, cycles[boundary][beam]["arrivals_bits"]) for beam in sorted(beams)]
        arrival_digest.update(json.dumps([boundary, arrivals], separators=(",", ":")).encode())
    totals = [sum(row["debt_after_bits"] for row in cycle.values()) for cycle in observed]
    debt_prefix = [
        {"cycles": n, "last_debt_bits": totals[n - 1], "mean_debt_bits": statistics.mean(totals[:n])}
        for n in sorted({max(1, len(totals) // 4), max(1, len(totals) // 2), len(totals)})
    ]
    global_rate = stats(run, "stat-global-fwd-app-throughput-scalar.txt")
    observation_start = max(0, last - 1_000 * SLOT_NS)
    recent = defaultdict(list)
    for tick in range(observation_start, last, SLOT_NS):
        for beam in slots[tick]:
            recent[beam].append(tick)
    largest_gap = {}
    for beam in sorted(beams):
        ticks = recent[beam]
        edges = [observation_start - SLOT_NS, *ticks, last]
        # Number of full unselected slots between activations, including
        # lengths of the observed edge fragments.
        largest_gap[beam] = max((b - a) // SLOT_NS - 1 for a, b in zip(edges, edges[1:]))
    return {
        "cycles": len(boundaries) - 1,
        "cells": len(beams),
        "concurrent_planned": cardinality,
        "satellite_arrival_bits": sum(row["arrivals_bits"] for cycle in cycles.values() for row in cycle.values()),
        "satellite_arrival_series_sha256": arrival_digest.hexdigest(),
        "frame_starts": frame_count,
        "off_plan_frame_starts": off_plan_starts,
        "frame_starts_crossing_slot_end": cross_boundary,
        "max_simultaneous_frame_carriers": max_live_carriers,
        "same_carrier_overlap_starts": overlap_on_same_carrier,
        "observed_user_frame_used_bytes": sum(used_bytes.values()),
        "min_selected_cycle_cell_capacity_margin_bits": min(margins),
        "selected_cycle_cells_below_planned_service": sum(value < 0 for value in margins),
        "selected_cycle_cells_with_exact_reserved_capacity": sum(value == 0 for value in margins),
        "selected_cycle_cells": len(margins),
        "cycle_cells_with_empty_arrivals_but_positive_capacity":
            sum(row["arrivals_bits"] == 0 and row["capacity_bits"] > 0
                for cycle in observed for row in cycle.values()),
        "hindsight_cycles_with_nonpositive_planned_slack": sum(x <= 0 for x in realized_slack),
        "min_hindsight_planned_slack_bits_per_cell_cycle": min(realized_slack),
        "slack_of_empirical_mean_arrivals_bits_per_cell_cycle":
            planned_slack(empirical_means, cycles[0], horizon, cardinality),
        "max_planning_score_gap_bit_squared": max(score_gaps),
        "max_doubled_drift_inequality_residual_bit_squared": max(drift_residuals),
        "final_debt_bits": sum(prior.values()),
        "total_debt_prefixes": debt_prefix,
        "max_total_debt_bits": max(totals),
        "max_total_orbiter_llc_queue_bytes": max(
            sum(row["queue_bytes"] for row in cycle.values()) for cycle in observed),
        "longest_unselected_run_slots_by_beam_last_second": largest_gap,
        "mean_total_debt_bits": statistics.mean(sum(row["debt_after_bits"] for row in cycle.values())
                                                for cycle in cycles.values()),
        "match_wall_median_ns": statistics.median(next(iter(cycle.values()))["match_wall_ns"]
                                                  for cycle in cycles.values()),
        "application_throughput_kbit_per_sec_by_beam": rates,
        "application_global_throughput_kbit_per_sec": next(iter(global_rate.values()), None),
        "application_delay_sec_by_beam": app_delay or delay,
        "device_jitter_sec_by_beam": jitter,
        **app_aggregate,
        **source_generation(run, last),
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path)
    parser.add_argument("--cardinality", type=int, required=True)
    parser.add_argument("--horizon", type=int, default=15)
    parser.add_argument("--policy", choices=("deficit", "carrier-rr"), default="deficit")
    args = parser.parse_args()
    print(json.dumps(audit(args.run, args.cardinality, args.horizon, args.policy),
                     indent=2, allow_nan=False))
