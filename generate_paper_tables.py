#!/usr/bin/env python3
"""Build the paper tables from verified, instance-level report exports.

Requires Python 3.11 or later. The overall table also discovers audited
Rubik exports and completed unified searches under --unified.
"""
import argparse
import csv
import hashlib
import json
import re
import sys
from collections import Counter, defaultdict
from dataclasses import dataclass
from datetime import datetime, timezone
from decimal import Decimal, getcontext
from pathlib import Path

getcontext().prec = 50
ARMS = {(a, f) for a in ("bloom", "idths") for f in ("0", "1")}
NONTERMINAL = {"pending", "unverified_scheduler", "missing_result"}
TERMINAL = {
    "ok", "timeout", "process_timeout", "budget_too_small", "oom",
    "unavailable_calibration", "no_valid_calibration", "killed", "process_error",
    "invalid_result", "scheduler_failure", "scheduler_oom", "scheduler_out_of_memory",
    "scheduler_failed", "scheduler_timeout", "scheduler_cancelled",
    "allocation_timeout", "allocation_failure", "allocation_failed", "allocation_oom",
    "insufficient_memory", "calibration_failed", "calibration_failure", "execution_failure",
}
DASH = "--"
TIMEOUTS = {"timeout", "process_timeout"}
METRICS = ("paired_arithmetic", "paired_geometric", "overall_arithmetic", "overall_geometric")


def require(condition, message):
    if not condition:
        raise ValueError(message)


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8"))


def read_csv(path):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        reader = csv.DictReader(stream)
        require(reader.fieldnames and len(set(reader.fieldnames)) == len(reader.fieldnames),
                f"{path}: invalid CSV header")
        rows = list(reader)
        require(all(None not in row and None not in row.values() for row in rows),
                f"{path}: invalid CSV row width")
    return rows


def verify_hash(path, expected):
    data = path.read_bytes()
    require(any(hashlib.sha256(blob).hexdigest() == expected
                for blob in (data, data.replace(b"\r\n", b"\n"))),
            f"{path}: SHA-256 mismatch")


@dataclass(frozen=True, order=True)
class Configuration:
    domain: str
    size: int
    suite: str
    heuristic: str
    ratio: Decimal

    @property
    def label(self):
        if self.domain == "pancake":
            return f"Pan-{self.size}" + (" (FG2)" if self.suite == "fg2" else "")
        if self.domain == "rubik":
            return f"Rubik ({self.size}-move)" if self.size else "Rubik"
        return {"stp": "STP", "hanoi": "Hanoi"}.get(self.domain, self.domain.capitalize())

    @property
    def heuristic_label(self):
        if self.heuristic == "manhattan":
            return "MD"
        if self.heuristic.startswith("pdb-"):
            return "PDB " + self.heuristic[4:].replace("-", "/")
        if self.heuristic.startswith("pdb"):
            return "PDB " + self.heuristic[3:]
        return self.heuristic.capitalize()


@dataclass(frozen=True)
class Outcome:
    status: str
    seconds: Decimal | None
    length: int | None
    budget: int | None
    deadline: int


def record(status, time, length, optimal, budget, deadline):
    require(status in TERMINAL | NONTERMINAL, f"unknown status {status!r}")
    require(isinstance(deadline, int) and deadline > 0, f"invalid search deadline {deadline}")
    if status != "ok":
        return Outcome(status, None, None, budget, deadline)
    seconds = Decimal(time)
    require(seconds.is_finite() and 0 < seconds <= deadline,
            f"invalid successful search time {time}")
    length = int(length)
    require(length >= 0 and length == int(optimal) and budget is not None and budget > 0,
            "invalid successful solution length or budget")
    return Outcome(status, seconds, length, budget, deadline)


def insert(mapping, key, value):
    require(key not in mapping, f"duplicate record {key}")
    mapping[key] = value


@dataclass
class Cohort:
    config: Configuration
    date: datetime
    source: Path
    runs: dict
    flags: tuple = ("0", "1")


def audited_rubik(folder):
    """Match each search slot to its calibrated cube and configured watchdog."""
    audit = read_json(folder / "audit.json")
    hashes = audit["files_sha256"]
    verify_hash(folder / "plan.json", hashes["plan.json"])
    plan = read_json(folder / "plan.json")
    date = datetime.fromisoformat(audit["snapshot"]).astimezone(timezone.utc)
    arms = [(arm, str(flag)) for arm, flag in plan["arms"]]
    require(set(arms) == ARMS, f"{folder}: invalid Rubik arms")
    for phase, info in audit["groups"].items():
        source = folder / f"summaries/{phase}.csv"
        selection = folder / f"selection/{phase}.json"
        for path in (source, selection):
            verify_hash(path, hashes[path.relative_to(folder).as_posix()])
        rows = read_csv(source)
        require(Counter(row["status"] for row in rows) == info["outcomes"],
                f"{source}: status totals differ from audit")
        cases = read_json(selection)["selected"]
        require(len(cases) == info["qualified"], f"{source}: incorrect calibration count")
        if not cases:
            continue
        slots = {}
        for row in rows:
            insert(slots, int(row["task"]), row)
        deadline = plan["korf_watchdog_seconds" if phase == "korf" else "length_watchdog_seconds"]
        for i, ratio in enumerate(plan["ratios"]):
            cfg = Configuration("rubik", max(0, cases[0]["walk"]), phase, plan["heuristic"], Decimal(ratio))
            runs = {}
            for slot, case in enumerate(cases):
                cal = case["calibration"]
                require(cal["best_um_states"] > 0 and cal["state_bits"] > 0 and cal["references"]
                        and case["walk"] == cases[0]["walk"], f"{source}: invalid calibrated cube {slot}")
                budget = int(cal["best_um_states"] * cal["state_bits"] * cfg.ratio / 8)
                for j, (arm, flag) in enumerate(arms):
                    task = (slot * len(plan["ratios"]) + i) * len(arms) + j
                    row = slots[task]
                    status = row["status"]
                    if status == "allocation_timeout":
                        require(row["scheduler_state"] == "TIMEOUT", f"{source}: invalid allocation timeout")
                    else:
                        expected = dict(phase=phase, slot=slot, ratio=ratio, arm=arm, f2f=flag,
                                        instance=case["instance"], walk=case["walk"], seed=case["seed"],
                                        heuristic=cfg.heuristic, target_bytes=budget, deadline_seconds=deadline,
                                        expected_length=cal["solution_length"], best_um_states=cal["best_um_states"],
                                        state_bits=cal["state_bits"])
                        require(all(row[k] == str(v) for k, v in expected.items()),
                                f"{source}: inconsistent task {task}")
                        if status in TIMEOUTS | {"ok"}:
                            require(row["binary_sha256"] == audit["binary_sha256"]
                                    and row["endpoint"] == cal["endpoint"]
                                    and (row["scheduler_state"], row["scheduler_exit"]) == ("COMPLETED", "0:0")
                                    and row["exit_code"] == ("0" if status == "ok" else "124"),
                                    f"{source}: unverified search {task}")
                    insert(runs, (str(case["instance"]), arm, flag),
                           record(status, row.get("time"), row.get("solution_length"),
                                  cal["solution_length"], budget, deadline))
            yield Cohort(cfg, date, source, runs)


def reviewed_pancake_oom(cfg, task, batch):
    """Apply the owner's reporting exception to one verified Slurm OOM."""
    if (cfg != Configuration("pancake", 20, "random", "gap-2", Decimal("0.5"))
            or task["instance"] != 70 or batch[0]["scheduler_job"] != "25967529_498"):
        return False
    # The four searches shared a Slurm step. Its OOM exit also appears on
    # the three completed searches, whose paths and traces were reviewed.
    require(all((r["scheduler_job"], r["scheduler_state"], r["scheduler_exit"])
                == ("25967529_498", "FAILED", "1:0") for r in batch),
            "Unexpected scheduler records for 25967529_498")
    outcomes = {(r["bloom_budget_percent"], r["f2f"]): (r["status"], r["exit_code"]) for r in batch}
    require(outcomes == {("0", "0"): ("killed", "137"), ("0", "1"): ("ok", "0"),
                         ("50", "0"): ("ok", "0"), ("50", "1"): ("ok", "0")},
            "Unexpected search outcomes for 25967529_498")
    print("Reporting 25967529_498 IDTHS -F2F OOM as a timeout at the configured deadline.")
    return True


def unified_cohorts(folder):
    """Read a completed collector export, omitting uncalibrated fallback budgets."""
    source = folder / "summary.csv"
    audit_path = folder / "audit.json"
    audit = read_json(audit_path)
    rows = read_csv(source)
    require(len(rows) == audit["rows"] and Counter(r["status"] for r in rows) == audit["statuses"],
            f"{source}: search ledger differs from audit")
    date = datetime.fromtimestamp(audit_path.stat().st_mtime, timezone.utc)
    stp = (folder / "plan.json").is_file()
    if stp:
        plan = read_json(folder / "plan.json")
        tasks = [task for group in plan["groups"].values() for task in group]
    else:
        tasks = read_json(folder / "tasks.json")
    require(len(rows) == len(tasks) * len(ARMS), f"{source}: incomplete collector export")
    groups = defaultdict(dict)
    for index, task in enumerate(tasks):
        batch = rows[index * len(ARMS):(index + 1) * len(ARMS)]
        if not stp and (task["budget_source"] != "best_um" or not task["calibration"]):
            continue
        cal = task if stp else task["calibration"]
        ratio = Decimal(task["percent"]) / 100
        domain = plan["domain"] if stp else task.get("domain", "rubik" if "phase" in task else "pancake")
        size = max(0, task.get("walk", task.get("size", 0)))
        suite = "korf100" if stp else task.get("phase", task.get("set", "random"))
        cfg = Configuration(domain, size, suite, plan["heuristic"] if stp else task["heuristic"], ratio)
        # Older unified collectors omit the watchdog from both the tasks and the ledger.
        configured = task.get("deadline_seconds", plan["deadline_seconds"] if stp else None)
        if configured is None and domain in {"pancake", "rubik"}:
            configured = 172800 if suite == "korf" else 43200
        bits, best = task["state_bits"], cal["best_um_states"]
        budget = ((max(2, int(best * ratio)) + 1) * bits + 7) // 8 if stp else int(best * bits * ratio / 8)
        require(best > 0 and bits == cal["state_bits"] > 0 and budget == task["budget_bytes"]
                and task["optimal_length"] == cal["optimal_length"],
                f"{source}: inconsistent calibration for task {index}")
        reviewed_oom = reviewed_pancake_oom(cfg, task, batch)
        for row in batch:
            arm = {"0": "idths", "50": "bloom"}[row["bloom_budget_percent"]]
            flag = row["f2f"]
            status = row["status"]
            deadline = int(row.get("deadline_seconds") or configured)
            require((arm, flag) in ARMS and all(row[k] == str(task[k]) for k in
                    ("instance", "percent", "budget_bytes", "optimal_length", "state_bits")),
                    f"{source}: task {index} differs from plan")
            if status in TIMEOUTS | {"ok"}:
                require((reviewed_oom or (row["scheduler_state"], row["scheduler_exit"]) == ("COMPLETED", "0:0"))
                        and row["exit_code"] == ("0" if status == "ok" else "124")
                        and (not task.get("deadline_seconds") or deadline == task["deadline_seconds"]),
                        f"{source}: unverified search for task {index}")
            if status == "ok":
                require(int(row["logical_budget_bytes"]) == budget and row["heuristic"] == cfg.heuristic,
                        f"{source}: wrong search settings for task {index}")
            if reviewed_oom and status == "killed":
                status = "timeout"
            insert(groups[cfg], (str(task["instance"]), arm, flag),
                   record(status, row.get("time"), row.get("solution_length"), task["optimal_length"], budget, deadline))
    for cfg, runs in groups.items():
        if all(r.status not in NONTERMINAL for r in runs.values()):
            yield Cohort(cfg, date, source, runs)


def snapshot_sources(folder):
    latest_path = folder / "latest.json"
    if latest_path.is_file():
        latest = read_json(latest_path)
        date = datetime.strptime(latest["snapshot_utc"], "%Y%m%dT%H%M%SZ").replace(tzinfo=timezone.utc)
        yield date, folder / latest["outcomes"], latest
    for path in sorted(folder.glob("review-*.json")):
        review = read_json(path)
        if "completed_outcomes" in review:
            date = datetime.fromisoformat(review["snapshot"]).astimezone(timezone.utc)
            yield date, folder / review["completed_outcomes"], review


def campaign_cohorts(folder):
    manifest_path = folder / "manifest.json"
    if not manifest_path.is_file():
        return
    plan = read_json(folder / "plan.json")
    verify_hash(manifest_path, plan["manifest_sha256"])
    manifest = {}
    expected = defaultdict(set)
    configs = {}
    calibration = {}
    calibrated = set()
    for case in read_json(manifest_path):
        cfg = Configuration(case["domain"], int(case.get("size", 0)), case.get("set", "random"),
                            case["heuristic"], Decimal(case["ratio"]))
        require(0 < cfg.ratio <= 1, f"{folder}: invalid memory ratio for {cfg}")
        task = str(case["task"])
        key = (str(case["instance"]), case["arm"], str(case["f2f"]))
        require(key[1:] in ARMS and key not in expected[cfg], f"{folder}: invalid arm {key}")
        insert(manifest, task, case)
        configs[task] = cfg, key
        expected[cfg].add(key)
        metadata = case["calibration"]
        if case["unavailable"]:
            require(not case.get("memory_budget_bytes") and not metadata,
                    f"{folder}: unavailable calibration has a budget")
            continue
        calibrated.add(cfg)
        best, bits = int(metadata["best_um_states"]), int(metadata["state_bits"])
        require(best > 0 and bits == int(case["state_bits"]) > 0
                and int(metadata["solution_length"]) == int(case["optimal_length"])
                and int(best * bits * cfg.ratio / 8) == int(case["memory_budget_bytes"]),
                f"{folder}: invalid budget or calibration for task {task}")
        if "astar_states" in metadata:
            require(best == min(int(metadata[f"{name}_states"])
                                for name in ("astar", "rev_astar", "mm")),
                    f"{folder}: incorrect best UM for task {task}")
        cal_key = (cfg.domain, cfg.size, cfg.suite, cfg.heuristic, key[0])
        signature = (best, bits, int(case["optimal_length"]))
        require(calibration.setdefault(cal_key, signature) == signature,
                f"{folder}: conflicting calibration for {cal_key}")
    require(len(manifest) == plan.get("planned_searches", plan.get("planned")),
            f"{folder}: manifest count differs from plan")
    for cfg, keys in expected.items():
        require(keys == {(i, a, f) for i, _, _ in keys for a, f in ARMS},
                f"{folder}: incomplete planned arms for {cfg}")

    for date, source, meta in snapshot_sources(folder):
        reviewed = "completed_outcomes" in meta
        if reviewed:
            verify_hash(source, meta["completed_outcomes_sha256"])
            verify_hash(manifest_path, meta["manifest_sha256"])
        rows = read_csv(source)
        require(len(rows) == meta.get("completed_results", meta.get("planned")),
                f"{source}: ledger count differs from metadata")
        if not reviewed:
            require(Counter(row["status"] for row in rows) == meta["statuses"],
                    f"{source}: status totals differ from metadata")
        groups = defaultdict(dict)
        for row in rows:
            task = row["task"]
            case = manifest[task]
            cfg, key = configs[task]
            status = row["status"]
            fields = ("domain", "size", "set", "heuristic", "instance", "ratio", "arm",
                      "f2f", "seconds", "memory_budget_bytes", "optimal_length", "state_bits")
            require(all(str(case.get(field, "")) == row[field] for field in fields if field in row),
                    f"{source}: task {task} conflicts with manifest")
            clean = (row["scheduler_state"], row["scheduler_exit"]) == ("COMPLETED", "0:0")
            require(clean or status not in {"ok", "budget_too_small"} | TIMEOUTS,
                    f"{source}: task {task} lacks a clean scheduler exit")
            require(not case["unavailable"] or status not in TIMEOUTS | {"ok"},
                    f"{source}: uncalibrated search {task}")
            if row.get("binary_sha256") and plan.get("binary_sha256"):
                require(row["binary_sha256"] == plan["binary_sha256"],
                        f"{source}: wrong binary for task {task}")
            insert(groups[cfg], key, record(status, row["time"], row["solution_length"],
                                           case.get("optimal_length"), case.get("memory_budget_bytes"),
                                           int(case["seconds"])))
        if reviewed and all(cfg.domain == "pancake" for cfg in expected):
            for item in meta["cohorts"]:
                size, *set_name = item["size"].split()
                cfg = Configuration("pancake", int(size), set_name[0].lower() if set_name else "random",
                                    item["heuristic"], Decimal(item["ratio"]))
                require(len(groups[cfg]) == 4 * item.get("verified", 0)
                        and len(expected[cfg]) == 4 * item["planned"],
                        f"{source}: cohort counts differ from review for {cfg}")
        missing = []
        for cfg, keys in sorted(expected.items()):
            runs = groups[cfg]
            verified = {key for key, run in runs.items() if run.status not in NONTERMINAL}
            if verified != keys or cfg not in calibrated:
                missing.append(f"{cfg.label} {cfg.heuristic_label} {percent(cfg.ratio)} "
                               f"({len(verified)}/{len(keys)} terminal)")
            if cfg in calibrated:
                flags = tuple(f for f in ("0", "1") if all(k in verified for k in keys if k[2] == f))
                if flags:
                    yield Cohort(cfg, date, source, runs, flags)
        if missing:
            tally = Counter(row["status"] for row in rows)
            print(f"{source.name}: snapshot outcomes "
                  + ", ".join(f"{s}={n}" for s, n in sorted(tally.items())))
            print(f"{source.name}: incomplete or uncalibrated configurations: " + ", ".join(missing))


def stp_cohorts(folder):
    plan = read_json(folder / "plan.json")
    source = folder / "summary.csv"
    require(plan["repetitions"] == 1 and {(a, str(f)) for a, f in plan["arms"]} == ARMS,
            f"{folder}: unsupported STP plan")
    verify_hash(folder / "params.csv", plan["params_sha256"])
    calibration = read_json(folder / "calibration.json")
    params = {row["instance"]: row for row in read_csv(folder / "params.csv")}
    require(set(params) == set(calibration), f"{folder}: mismatched calibration population")
    rows = read_csv(source)
    require(len(rows) == plan["planned_searches"], f"{source}: wrong planned search count")
    groups = defaultdict(dict)
    for row in rows:
        instance = row["instance"]
        cal, param = calibration[instance], params[instance]
        ratio = Decimal(row["ratio"])
        cfg = Configuration(plan["domain"], 0, plan["instance_set"], plan["heuristic"], ratio)
        best, bits, optimal = (cal[k] for k in ("best_um_states", "state_bits", "optimal_length"))
        require(best > 0 and bits > 0 and best == min(r["states"] for r in cal["references"].values())
                and (param["status"], int(param["min_memory_items"]), int(param["solution_length"]))
                == ("ok", best, optimal), f"{source}: invalid calibration for {instance}")
        requested = best * bits * ratio
        kib = max(1, int(requested / 8192 + Decimal("0.5")))
        expected = dict(best_um_states=best, state_bits=bits, optimal_length=optimal,
                        percent=ratio * 100, target_bytes=int(requested / 8), bloom_bytes=kib * 1024,
                        idths_states=max(2, int(best * ratio)), recovery_capacity=kib * 4096 // bits,
                        calibration_ref=f"calibration.json#{instance}",
                        deadline_seconds=plan["deadline_seconds"])
        require(all(Decimal(row[k]) == v if isinstance(v, Decimal) else row[k] == str(v)
                    for k, v in expected.items()), f"{source}: inconsistent budget for {instance}")
        require((row["scheduler_state"], row["scheduler_exit"]) == ("COMPLETED", "0:0")
                and row["status"] in {"ok", "timeout"}
                and row["exit_code"] == ("0" if row["status"] == "ok" else "124"),
                f"{source}: unverified STP outcome for {instance}")
        insert(groups[cfg], (instance, row["mode"], row["f2f"]),
               record(row["status"], row["time"], row["solution_length"], optimal,
                      expected["target_bytes"], plan["deadline_seconds"]))

    pairs = {}
    for row in read_csv(folder / "paired.csv"):
        insert(pairs, (Decimal(row["ratio"]), row["instance"], row["f2f"]), row)
    comparisons = {}
    for row in read_csv(folder / "comparison.csv"):
        insert(comparisons, (Decimal(row["percent"]) / 100, row["f2f"]), row)
    for cfg, runs in sorted(groups.items()):
        require(set(runs) == {(i, a, f) for i in calibration for a, f in ARMS},
                f"{source}: incomplete cohort {cfg}")
        for flag in ("0", "1"):
            for i in calibration:
                ref = pairs.pop((cfg.ratio, i, flag))
                for arm in ("bloom", "idths"):
                    run = runs[i, arm, flag]
                    require(ref[f"{arm}_status"] == run.status and
                            ref[f"{arm}_length"] == (str(run.length) if run.length is not None else "") and
                            (run.seconds is None or Decimal(ref[f"{arm}_seconds"]) == run.seconds),
                            f"{source}: paired.csv disagrees for {cfg}, instance {i}, {arm}, F2F {flag}")
            bloom, trans = solved(runs, "bloom", flag), solved(runs, "idths", flag)
            bloom_times, trans_times = paired_times(bloom, trans)
            ref = comparisons.pop((cfg.ratio, flag))
            require(tuple(int(ref[k]) for k in ("planned", "bloom_solved", "idths_solved", "jointly_solved"))
                    == (len(calibration), len(bloom), len(trans), len(bloom_times)),
                    f"{source}: coverage differs from comparison.csv for {cfg}")
            if bloom_times:
                trans_over_bloom = compare_means(bloom_times, trans_times, geometric_mean).ratio
                verify_report_number(ref["geomean_idths_over_bloom"], trans_over_bloom)
            else:
                require(not ref["geomean_idths_over_bloom"], f"{source}: unexpected paired ratio for {cfg}")
        date = datetime.strptime(folder.name[-8:], "%Y%m%d").replace(tzinfo=timezone.utc)
        yield Cohort(cfg, date, source, runs)
    require(not comparisons and not pairs, f"{folder}: unexpected STP comparison rows")


def solved(runs, arm, flag):
    return {i: r for (i, a, f), r in runs.items() if a == arm and f == flag and r.status == "ok"}


def paired_times(bloom, trans):
    ids = sorted(bloom.keys() & trans.keys())
    require(all((bloom[i].length, bloom[i].budget) == (trans[i].length, trans[i].budget)
                for i in ids), "paired instances disagree on solution length or calibrated target budget")
    return [bloom[i].seconds for i in ids], [trans[i].seconds for i in ids]


def arithmetic_mean(times):
    return sum(times) / len(times)


def geometric_mean(times):
    ordered = sorted(times)
    if ordered[0] == ordered[-1]:
        return ordered[0]
    return (sum(value.ln() for value in ordered) / len(ordered)).exp()


@dataclass(frozen=True)
class RuntimeAverage:
    bloom_n: int
    trans_n: int
    bloom_seconds: Decimal | None
    trans_seconds: Decimal | None

    @property
    def ratio(self):
        if self.bloom_seconds is not None and self.trans_seconds is not None:
            return self.trans_seconds / self.bloom_seconds
        return None


def compare_means(bloom_times, trans_times, mean):
    return RuntimeAverage(len(bloom_times), len(trans_times),
                          mean(bloom_times) if bloom_times else None,
                          mean(trans_times) if trans_times else None)


@dataclass(frozen=True)
class RuntimePanel:
    timeout_seconds: int | None
    bloom_timeouts: int
    trans_timeouts: int
    bloom_excluded: int
    trans_excluded: int
    averages: tuple[RuntimeAverage, ...]


def runtime_panel(cohort, flag):
    runs = cohort.runs
    bloom = solved(runs, "bloom", flag)
    trans = solved(runs, "idths", flag)
    paired_bloom, paired_trans = paired_times(bloom, trans)
    arm_counts = [
        Counter(run.status for (_, a, f), run in runs.items() if a == arm and f == flag)
        for arm in ("bloom", "idths")
    ]
    deadlines = {run.deadline for (_, _, f), run in runs.items() if f == flag}
    deadline = next(iter(deadlines)) if len(deadlines) == 1 else None
    bloom_timeouts, trans_timeouts = (sum(counts[s] for s in TIMEOUTS) for counts in arm_counts)
    overall_bloom, overall_trans = [
        [run.seconds if run.status == "ok" else Decimal(run.deadline)
         for (_, a, f), run in runs.items() if a == arm and f == flag and run.status in TIMEOUTS | {"ok"}]
        for arm in ("bloom", "idths")
    ]
    pairs = ((paired_bloom, paired_trans), (overall_bloom, overall_trans))
    averages = tuple(compare_means(b, t, mean)
                     for b, t in pairs for mean in (arithmetic_mean, geometric_mean))
    return RuntimePanel(deadline, bloom_timeouts, trans_timeouts,
                        arm_counts[0].total() - len(overall_bloom),
                        arm_counts[1].total() - len(overall_trans), averages)


def verify_report_number(ref, calculated):
    require(abs(Decimal(ref) / calculated - 1) < Decimal("1e-12"),
            f"report value {ref} differs from recomputed {calculated}")


def percent(ratio):
    return format((ratio * 100).normalize(), "f") + r"\%"


def significant(value):
    rounded = value.quantize(Decimal(1).scaleb(value.adjusted() - 2))
    return format(rounded.quantize(Decimal(1).scaleb(rounded.adjusted() - 2)), "f")


def runtime(seconds):
    if seconds < 1:
        return significant(seconds * 1000) + r"\,ms"
    return significant(seconds) + r"\,s"


def bold(cell):
    return rf"\textbf{{{cell}}}"


def coverage_panel(cohort, flag):
    bloom = solved(cohort.runs, "bloom", flag)
    trans = solved(cohort.runs, "idths", flag)
    counts = [str(len(bloom)), str(len(trans))]
    if len(bloom) != len(trans):
        winner = int(len(trans) > len(bloom))
        counts[winner] = bold(counts[winner])
    return [*counts, str(len(bloom.keys() & trans.keys()))]


def runtime_times(average):
    values = (average.bloom_seconds, average.trans_seconds)
    times = [runtime(value) if value is not None else DASH for value in values]
    if all(value is not None for value in values) and values[0] != values[1]:
        winner = int(values[1] < values[0])
        times[winner] = bold(times[winner])
    return times


def runtime_cells(average):
    ratio = average.ratio
    return [*runtime_times(average), significant(ratio) if ratio is not None else DASH]


CAPTIONS = (
    r"Verified solves by F2F setting and percentage of best UM. Both counts shared solves. "
    r"Bold marks higher coverage. Dashes mark missing data.",
    r"Paired search times on the $n$ shared solves per F2F setting. "
    r"Each ratio divides the Trans mean by the Bloom mean. Bold marks the lower mean.",
    "Arithmetic mean search times over solved and\n"
    "timed-out instances, with timeouts assigned the configured\n"
    "time limit. Budget skips and execution failures are excluded.\n"
    "Bold marks the lower mean.",
)


def escape(label):
    return re.sub(r"([&#%_$])", r"\\\1", label)


def render(configs, table, panels, archived):
    labels = ["coverage", "paired-runtime", "overall-runtime"]
    label = labels[table]
    lines = [r"\begin{table*}[t]", r"\centering", r"\small",
             rf"\caption{{{CAPTIONS[table]}}}", rf"\label{{tab:{label}}}",
             r"\setlength{\tabcolsep}{4pt}",
             r"\renewcommand{\arraystretch}{0.94}"]
    headings = ["Domain", "Heuristic", r"Budget (\%)"]
    if table == 0:
        columns = ["Bloom", "Trans", "Both"]
        lines.extend([r"\begin{tabular}{@{}llrrrrrrr@{}}", r"\toprule",
                      r" & & & \multicolumn{3}{c}{$-\mathrm{F2F}$} & \multicolumn{3}{c}{$+\mathrm{F2F}$}\\",
                      r"\cmidrule(lr){4-6}\cmidrule(lr){7-9}"])
        headings.extend(columns * 2)
    elif table == 2:
        lines.extend([r"\begin{tabular}{@{}llrrrrr@{}}", r"\toprule",
                      r" & & & \multicolumn{2}{c}{$-\mathrm{F2F}$} & \multicolumn{2}{c}{$+\mathrm{F2F}$}\\",
                      r"\cmidrule(lr){4-5}\cmidrule(lr){6-7}"])
        headings.extend(["Bloom", "Trans"] * 2)
    else:
        columns = ["Bloom", "Trans", "Ratio"]
        lines.extend([r"\begin{tabular}{@{}llrcrrrrrrr@{}}", r"\toprule",
                      r" & & & & & \multicolumn{3}{c}{Arithmetic mean} & \multicolumn{3}{c}{Geometric mean}\\",
                      r"\cmidrule(lr){6-8}\cmidrule(lr){9-11}"])
        headings.extend(["F2F", "$n$", *columns, *columns])
    lines.extend([" & ".join(headings) + r"\\", r"\midrule"])
    previous = None
    for cfg in configs:
        new_domain = previous is None or previous.label != cfg.label
        new_heuristic = new_domain or previous.heuristic != cfg.heuristic
        if previous is not None and new_domain:
            lines.append(r"\midrule")
        elif new_heuristic and previous is not None:
            lines.append(r"\addlinespace[2pt]")
        budget = percent(cfg.ratio).removesuffix(r"\%")
        cells = [escape(cfg.label) if new_domain else "",
                 escape(cfg.heuristic_label) if new_heuristic else "", budget]
        if table == 0:
            for flag in ("0", "1"):
                cells.extend(coverage_panel(archived[cfg], flag))
            lines.append(" & ".join(cells) + r"\\")
        elif table == 2:
            for flag in ("0", "1"):
                panel = panels.get((cfg, flag))
                cells.extend(runtime_times(panel.averages[2]) if panel else [DASH, DASH])
            lines.append(" & ".join(cells) + r"\\")
        else:
            for flag, sign in (("0", "$-$"), ("1", "$+$")):
                averages = panels[cfg, flag].averages
                arith, geo = averages[:2]
                sample = str(arith.bloom_n)
                labels = cells if flag == "0" else ["", "", ""]
                row = [*labels, sign, sample, *runtime_cells(arith), *runtime_cells(geo)]
                lines.append(" & ".join(row) + r"\\")
        previous = cfg
    return "\n".join([*lines, r"\bottomrule", r"\end{tabular}", r"\end{table*}", ""])


def write_runtime_csv(path, selected, panels, archived, archived_panels, reports, unified):
    with path.open("w", encoding="utf-8", newline="") as stream:
        writer = csv.writer(stream, lineterminator="\n")
        writer.writerow(("domain", "size", "suite", "heuristic", "memory_ratio", "f2f", "metric",
                         "bloom_n", "trans_n", "bloom_seconds", "trans_seconds", "trans_over_bloom",
                         "timeout_seconds", "bloom_overall_timeouts", "trans_overall_timeouts",
                         "bloom_overall_excluded", "trans_overall_excluded", "source"))
        for (cfg, flag), cohort in selected.items():
            for index, metric in enumerate(METRICS):
                # Preserve the published paired and geometric statistics.
                original = cfg in archived and metric != "overall_arithmetic"
                source = (archived[cfg] if original else cohort).source
                panel = (archived_panels if original else panels)[cfg, flag]
                average = panel.averages[index]
                relative = (source.relative_to(reports) if source.is_relative_to(reports)
                            else Path("results/unified-domains") / source.relative_to(unified))
                writer.writerow((cfg.domain, cfg.size or "", cfg.suite, cfg.heuristic, cfg.ratio,
                                 flag, metric, average.bloom_n, average.trans_n,
                                 average.bloom_seconds, average.trans_seconds, average.ratio,
                                 panel.timeout_seconds, panel.bloom_timeouts, panel.trans_timeouts,
                                 panel.bloom_excluded, panel.trans_excluded,
                                 relative.as_posix()))


def latest_cohorts(candidates, paired=False):
    selected = {}
    for candidate in sorted(candidates, key=lambda c: (c.date, str(c.source))):
        if paired and len(candidate.flags) != 2:
            continue
        for flag in candidate.flags:
            key = (candidate.config, flag)
            previous = selected.get(key)
            require(previous is None or candidate.date != previous.date,
                    f"ambiguous campaign dates for {key}")
            selected[key] = candidate
    order = {"stp": 0, "pancake": 1, "rubik": 2, "hanoi": 3}

    def sort_key(key):
        cfg, flag = key
        return (order.get(cfg.domain, 4), cfg.domain, cfg.size, cfg.suite != "random",
                cfg.suite, cfg.heuristic, -cfg.ratio, flag)

    return {key: selected[key] for key in sorted(selected, key=sort_key)}


def main():
    base = Path(__file__).resolve().parent
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reports", type=Path, default=base / "Bihs-Bloom-reports")
    parser.add_argument("--unified", type=Path, default=base / "results/unified-domains",
                        help="directory of completed unified collector exports (audit, summary and plan or tasks)")
    parser.add_argument("--output", type=Path, default=base / "tables")
    args = parser.parse_args()
    candidates = []
    additional = []
    for folder in sorted((args.reports / "data").glob("stp-*")):
        if not (folder / "summary.csv").is_file():
            print(f"{folder}: uncollected STP campaign")
            continue
        candidates.extend(stp_cohorts(folder))
    for folder in sorted((args.reports / "campaigns").glob("*")):
        if (folder / "manifest.json").is_file():
            candidates.extend(campaign_cohorts(folder))
        elif (folder / "audit.json").is_file() and (folder / "selection").is_dir():
            additional.extend(audited_rubik(folder))
    for audit in sorted(args.unified.rglob("audit.json")):
        if (audit.parent / "summary.csv").is_file():
            additional.extend(unified_cohorts(audit.parent))
    published = latest_cohorts(candidates, paired=True)
    archived = {cfg: c for (cfg, flag), c in published.items() if flag == "0"}
    selected = latest_cohorts(candidates + additional)
    require(selected, "no eligible cohorts found")
    configs = dict.fromkeys(cfg for cfg, _ in selected)
    panels = {key: runtime_panel(c, key[1]) for key, c in selected.items()}
    archived_panels = {key: runtime_panel(c, key[1]) for key, c in published.items()}
    filenames = ("coverage.tex", "runtime.tex", "runtime_overall.tex")
    outputs = [render(archived, 0, archived_panels, archived), render(archived, 1, archived_panels, archived),
               render(configs, 2, panels, archived)]
    args.output.mkdir(parents=True, exist_ok=True)
    for name, content in zip(filenames, outputs, strict=True):
        path = args.output / name
        if not path.is_file() or path.read_bytes() != content.encode("utf-8"):
            path.write_text(content, encoding="utf-8", newline="\n")
    write_runtime_csv(args.output / "runtime.csv", selected, panels, archived, archived_panels,
                      args.reports, args.unified)
    source_cohorts = defaultdict(list)
    for (cfg, flag), cohort in selected.items():
        source_cohorts[cohort.source].append((cfg, flag))
    for source, selected_cohorts in sorted(source_cohorts.items()):
        tally = Counter(run.status for key in selected_cohorts
                        for (_, _, f), run in selected[key].runs.items() if f == key[1])
        print(f"{source}: {len(selected_cohorts)} selected F2F panels; "
              + ", ".join(f"{s}={n}" for s, n in sorted(tally.items())))
        for cfg, flag in selected_cohorts:
            print(f"  {cfg.label} {cfg.heuristic_label} {percent(cfg.ratio)} F2F {flag}")
    for (cfg, flag), panel in panels.items():
        for metric, average in zip(METRICS, panel.averages, strict=True):
            if average.ratio is None:
                print(f"{cfg.label} {cfg.heuristic_label} {percent(cfg.ratio)} F2F {flag}: "
                      f"{metric} unavailable (Bloom n={average.bloom_n}, Trans n={average.trans_n})")
    print(f"Wrote three tables and the runtime CSV with {len(configs)} configurations.")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, KeyError, ArithmeticError, OSError) as exc:
        sys.exit(f"Table generation failed: {exc}")
