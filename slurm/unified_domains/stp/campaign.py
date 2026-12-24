#!/usr/bin/env python3
import csv
import hashlib
import json
import os
import subprocess
import sys
from collections import Counter
from decimal import Decimal
from pathlib import Path

ROOT = Path(__file__).resolve().parent
REPO = ROOT.parents[2]
ARCHIVE = REPO / "results/paper-20261202/stp"
PILOT = REPO / "results/unified-stp-legacy-match"
PARAMS = ROOT / "params.csv"
BINARY = ROOT / "unified"
ARMS = (("0", "0"), ("50", "0"), ("0", "1"), ("50", "1"))
DEADLINE = 1800
SEED = 42

def settings(mode, f2f):
    return ("bloom", "fixed") if (mode, f2f) == ("50", "0") else ("idths", "idths")


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def read(path):
    return json.loads(path.read_text())


def save(path, payload):
    with path.open("x") as stream:
        json.dump(payload, stream, indent=2)
        stream.write("\n")


def csv_rows(path):
    with path.open(newline="") as stream:
        reader = csv.DictReader(stream)
        assert reader.fieldnames and len(reader.fieldnames) == len(set(reader.fieldnames)), path
        rows = list(reader)
    assert all(None not in row and None not in row.values() for row in rows), path
    return rows


def prepare():
    archive = read(ARCHIVE / "plan.json")
    assert archive["params_sha256"] == digest(PARAMS)
    assert archive["heuristic"] == "manhattan" and archive["deadline_seconds"] == DEADLINE
    assert digest(BINARY) == (PILOT / "binary.sha256").read_text().split()[0]
    pilot_rows = csv_rows(PILOT / "runs.csv")
    assert len(pilot_rows) == 108 and all(row["status"] == "ok" and row["exit_code"] == "0" for row in pilot_rows)
    calibration = read(ARCHIVE / "calibration.json")
    groups = {}
    for name in ("normal", "high"):
        tasks = read(ARCHIVE / f"{name}.json")
        assert len(tasks) == archive[f"{name}_tasks"]
        for task in tasks:
            reference = calibration[str(task["instance"])]
            assert reference["best_um_states"] == task["best_um_states"] and reference["optimal_length"] == task["optimal_length"]
            assert reference["state_bits"] == task["state_bits"] == 45
            assert task["deadline_seconds"] == DEADLINE
            assert task["percent"] in (1, 10, 50)
            # Counts include the entry that reaches legacy's historical scan trigger.
            capacity = max(2, task["best_um_states"] * task["percent"] // 100) + 1
            task.update(legacy_capacity=capacity, budget_bytes=(capacity * task["state_bits"] + 7) // 8)
        groups[name] = tasks
    planned = [(case["instance"], case["percent"]) for tasks in groups.values() for case in tasks]
    assert len(planned) == 300 and set(planned) == {(i, p) for i in range(100) for p in (1, 10, 50)}
    save(ROOT / "plan.json", dict(groups=groups, arms=ARMS, deadline_seconds=DEADLINE, repetitions=1,
         domain="stp", heuristic="manhattan", policies={f"{mode}-{f2f}": settings(mode, f2f) for mode, f2f in ARMS},
         budget_rounding="legacy-idths", bloom_seed=SEED, params_sha256=digest(PARAMS),
         binary_sha256=digest(BINARY), binary_pilot="25802398", archived_calibration=str(ARCHIVE / "calibration.json"),
         calibration_sha256=digest(ARCHIVE / "calibration.json"), expected_searches=4 * len(planned)))
    print(f"Prepared {len(planned)} calibrated instance/budget pairs and {4 * len(planned)} searches", flush=True)


def run_arm(task, group, index, mode, f2f):
    folder = ROOT / "runs" / group / str(index) / f"bloom{mode}-f2f{f2f}"
    folder.mkdir(parents=True, exist_ok=True)
    if (folder / "result.json").exists():
        return
    attempt = folder / f"attempt-{os.environ.get('SLURM_RESTART_COUNT', '0')}"
    attempt.mkdir()
    policy, matching = settings(mode, f2f)
    output, bounds, rss = (attempt / name for name in ("summary.csv", "bounds.csv", "rss.txt"))
    command = [str(BINARY), "--instance", str(task["instance"]), "--params-input", str(PARAMS),
               "--budget-percent", str(task["percent"]), "--bloom-budget-percent", mode, "--split-policy", policy,
               "--exact-matching", matching, "--budget-rounding", "legacy-idths",
               "--f2f", f2f, "--bloom-seed", str(SEED), "--summary-output", str(output), "--bounds-output", str(bounds)]
    save(attempt / "command.json", command)
    with (attempt / "stdout.log").open("x") as stdout, (attempt / "stderr.log").open("x") as stderr:
        rc = subprocess.run(["/usr/bin/time", "-q", "-f", "%M", "-o", str(rss),
                            "timeout", "-k", "15s", f"{DEADLINE}s", *command], cwd=attempt,
                            stdout=stdout, stderr=stderr).returncode
    record = dict(task, bloom_budget_percent=mode, f2f=f2f, exit_code=rc, split_policy=policy, exact_matching=matching, attempt=str(attempt),
                  peak_rss_kib=rss.read_text().strip() if rss.exists() else "",
                  scheduler_job=f"{os.environ['SLURM_ARRAY_JOB_ID']}_{index}")
    if rc in (124, 137):
        status = "timeout" if rc == 124 else "killed"
    elif not output.exists():
        status = "process_error"
    else:
        try:
            row, = csv_rows(output)
            assert row["domain"] == "stp" and row["heuristic"] == "manhattan" and int(row["instance"]) == task["instance"]
            assert int(row["budget_percent"]) == task["percent"] and (row["bloom_budget_percent"], row["f2f"]) == (mode, f2f)
            assert (row["split_policy"], row["exact_matching"]) == (policy, matching) and row["budget_rounding"] == "legacy-idths"
            assert int(row["best_um_states"]) == task["best_um_states"] and int(row["logical_budget_bytes"]) == task["budget_bytes"]
            assert int(row["filter_bytes"]) == task["budget_bytes"] * int(mode) // 100
            exact_bytes = task["budget_bytes"] - int(row["filter_bytes"])
            assert int(row["peak_exact_states"]) <= int(row["exact_capacity"]) == exact_bytes * 8 // task["state_bits"]
            if mode == "0":
                assert row["min_items"] == row["forward_bloom_scans"] == row["backward_bloom_scans"] == "0"
                assert int(row["exact_capacity"]) == task["legacy_capacity"]
            status = row["status"]
            if status == "ok":
                assert rc == 0 and int(row["solution_length"]) == task["optimal_length"]
                assert Decimal(0) < Decimal(row["time"]) <= DEADLINE
                trace = csv_rows(bounds)
                assert len(trace) == int(row["bound_cycles"])
                assert int(trace[-1]["cumulative_expanded"]) == int(row["expanded"])
                if mode == "50":
                    assert int(row["forward_bloom_scans"]) + int(row["backward_bloom_scans"]) > 0
            record.update(row)
        except (AssertionError, KeyError, ValueError, OSError, TypeError) as error:
            status = "invalid_result"
            record["validation_error"] = f"{type(error).__name__}: {error}"
    record["status"] = status
    save(attempt / "result.json", record)
    os.link(attempt / "result.json", folder / "result.json")
    print(f"STP {task['instance']} {task['percent']}% Bloom {mode}% F2F {f2f}: {status}", flush=True)


def run(group, index):
    plan = read(ROOT / "plan.json")
    case = plan["groups"][group][index]
    assert digest(PARAMS) == plan["params_sha256"] and digest(BINARY) == plan["binary_sha256"]
    # Alternate order while keeping all four arms on the same allocation.
    arms = ARMS if index % 2 == 0 else tuple(reversed(ARMS))
    for mode, f2f in arms:
        run_arm(case, group, index, mode, f2f)


def collect(normal, high):
    plan = read(ROOT / "plan.json")
    accounting = subprocess.check_output(
        ["sacct", "-n", "-X", "-P", "-j", f"{normal},{high}", "-o", "JobID,State%32,ExitCode"], text=True)
    allocation = {job: (state, code) for job, state, code in (row.split("|") for row in accounting.splitlines())}
    records = []
    for group, array in (("normal", normal), ("high", high)):
        for index, case in enumerate(plan["groups"][group]):
            job = f"{array}_{index}"
            state, code = allocation.get(job, ("missing", ""))
            for mode, f2f in ARMS:
                output = ROOT / "runs" / group / str(index) / f"bloom{mode}-f2f{f2f}" / "result.json"
                if output.exists():
                    row = read(output)
                    assert row["scheduler_job"] == job
                else:
                    row = dict(case, bloom_budget_percent=mode, f2f=f2f, status="missing_result", scheduler_job=job)
                records.append(dict(row, scheduler_state=state, scheduler_exit=code))
    assert len(records) == plan["expected_searches"]
    keys = {(row["instance"], row["percent"], row["bloom_budget_percent"], row["f2f"]) for row in records}
    assert len(keys) == len(records)
    with (ROOT / "summary.csv").open("x", newline="") as stream:
        fields = sorted(set().union(*(row.keys() for row in records)))
        writer = csv.DictWriter(stream, fieldnames=fields)
        writer.writeheader()
        writer.writerows(records)
    counts = Counter(row["status"] for row in records)
    save(ROOT / "audit.json", dict(arrays=[normal, high], statuses=counts, rows=len(records),
         scheduler_states=Counter(row["scheduler_state"] for row in records)))
    print(dict(counts), flush=True)


if __name__ == "__main__":
    command, *args = sys.argv[1:]
    if command == "run":
        run(args[0], int(args[1]))
    else:
        {"prepare": prepare, "collect": collect}[command](*args)
