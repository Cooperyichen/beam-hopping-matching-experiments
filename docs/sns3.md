# Research SNS3

The Satellite Network Simulator 3 (SNS3) experiment compares fixed carrier groups with global carrier assignment. Each cell retains its own virtual deficit across frequency changes. The simulator uses the native geo-33E footprint geometry, forward application traffic and network regeneration.

## Build and verify

Use Linux with Git, a C++23 compiler, Python 3.12, uv, Bash, GNU coreutils and /usr/bin/time. Run from the repository root. The build downloads pinned repositories and scenario data. Choose a fresh directory outside the checkout. Set SNS3_LAUNCHER_PYTHON to an absolute interpreter path if python3.12 is unavailable on PATH.

```bash
export SNS3_DEFICIT_ROOT="$HOME/research-sns3-study"
bash examples/sns3/bootstrap.sh "$SNS3_DEFICIT_ROOT"
bash examples/sns3/compare.sh
```

The [bootstrap script](../examples/sns3/bootstrap.sh) pins ns-3.46, satellite, traffic, statistics and the optional low Earth orbit scenario. The satellite submodule pins [scenario data](https://github.com/sns3/sns3-data/tree/4200675fa10f3eb9ba3627bc664240a331be4ba9). The [source overlay](../src/sns3/README.md) preserves native module paths. Rebuild after source edits. The [runner](../examples/sns3/run-case.sh) checks source hashes and saves commands, binary hashes and packet traces beneath the study directory. Each run requires a fresh identifier. To check existing paired output run the following command.

```bash
python3 tests/sns3/audit_global.py "$SNS3_DEFICIT_ROOT"
```

## Experiment design

The [fixture](../examples/sns3/fixtures/geo8-exclusive-cell1.txt) lists allowed cell and frequency identifiers. Cell 1 belongs to group 1 in the control and can use only group 2 in the global study. Cells 2 through 8 can use either group. Omitting the fixture in global mode enables all installed groups. The paired experiment uses three terminals per cell, 4 Mbps during ON periods, 512 byte datagrams, 330 MHz per carrier, fixed power, seed 12345 and run 1. Each 15 ms decision cycle contains fifteen 1 ms slots. The simulation runs for 1.501 seconds and the audit covers 100 complete cycles.

The [fixed matcher](../src/sns3/model/satellite-deficit-matching.h) selects winners within installed groups. The [global matcher](../src/sns3/model/satellite-global-matching.h) selects cells by descending deficit times planned service and checks feasibility through augmenting paths. Each compatible carrier offers the same planned capacity to a given cell. Under that assumption the matchable cell sets form a transversal matroid, so greedy selection is exact. Tied frequency preferences rotate by slot. The [controller](../src/sns3/model/satellite-dynamic-bstp-fixed-resources.inc) updates the transmitter channel and terminal receiver registration. Propagation events retain the channel selected at transmission. This assumes ideal tuning synchronized to arriving signals, with zero acquisition time.

The [deficit contract](deficit.md) uses arrivals at the satellite user queue and observed reserved capacity including idle grants. Application deliveries are measured separately. Frequency changes preserve each cell's deficit. The audit checks feasibility, exhaustive score optimality, concurrency, frame timing, reserved bits, recurrence and identical satellite arrivals in both runs.

## Recorded evidence

| Observed quantity | Fixed groups | Global assignment |
|---|---:|---:|
| User frames | 5584 | 5749 |
| Cell 1 transmit frequency group | 1 | 2 |
| Cell 1 application datagrams received | 2128 | 2147 |
| Cells using both groups across slots | 0 | 7 |
| Peak simultaneous carriers | 2 | 2 |

The [paired audit](../results/sns3/geo8-witness-audit.log) demonstrates cross-group delivery by exclusive frequency eligibility and the transmitter trace. The single pair supports a functional check. It provides limited evidence for performance ranking.

The [prior fixed-group study](../results/sns3/study-summary.json) compares deficit control with carrier round robin on 12 and 72 cells over five paired runs per condition, including a shorter overload window. The [12-cell](../results/sns3/geo12-t1-audit.json) and [72-cell](../results/sns3/geo72-t1-audit.json) sensitivity checks use a 1 ms update. The [kernel timings](../results/sns3/matching-scaling.csv) and [MOSEK comparison](../results/sns3/matching-mosek-paired-01.csv) apply to fixed groups. Uniform conditional service slack remains an analytical assumption.
