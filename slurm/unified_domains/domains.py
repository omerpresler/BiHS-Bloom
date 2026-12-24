"""Calibrated, sequential Pancake and Rubik campaigns for the unified runner."""
import csv
import hashlib
import json
import math
import os
import subprocess
import sys
import tempfile
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parent
RESULTS = ROOT.parent
PAN = RESULTS / "paper-20261203/pancake"
FRESH = RESULTS / "fresh_bytes_20261016/calibration"
RUBIK = RESULTS / "paper-20261212/rubik-recovery"
KORF = RUBIK.with_name("rubik-korf-supplement")
RETRIES = RUBIK.with_name("rubik-korf-highmem")
PDB = RESULTS / "rubik_sweeps_20261024/pdb"
BIN = ROOT / "bin/domains"
ARMS = [(0, 0), (50, 0), (0, 1), (50, 1)]
REFERENCES = ("astar", "rev_astar", "mm")
BITS = {12: 29, 14: 37, 16: 45, 20: 62, 45: 187}
SIZES = (12, 14, 16, 20, 45)
LIMIT = 43200


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def read(path):
    return json.loads(path.read_text())


def save(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.exists():
        assert read(path) == data, path
        return
    with path.open("x") as stream:
        json.dump(data, stream, indent=2)
        stream.write("\n")


def csv_rows(path):
    with path.open(newline="") as stream:
        reader = csv.DictReader(stream)
        assert reader.fieldnames and len(reader.fieldnames) == len(set(reader.fieldnames))
        rows = list(reader)
    assert all(None not in row and None not in row.values() for row in rows)
    return rows


def selected(references, bits):
    if not references:
        return None
    lengths = {int(r["solution_length"]) for r in references}
    assert len(lengths) == 1 and all(int(r["memory_items"]) > 0 for r in references)
    return dict(best_um_states=min(int(r["memory_items"]) for r in references),
                optimal_length=lengths.pop(), state_bits=bits,
                references=[r["reference"] for r in references])


def prepare_pan():
    assert sha(PAN / "manifest.json") == read(PAN / "plan.json")["manifest_sha256"]
    original = [r for r in read(PAN / "manifest.json") if r["set"] == "random" and
                r["ratio"] == "0.5" and r["arm"] == "bloom" and r["f2f"] == 0]
    cases = {size: [] for size in SIZES}
    for row in original:
        size, instance, heuristic = row["size"], row["instance"], row["heuristic"]
        group, bits = row.get("group"), BITS[size]
        if size == 12:
            cal = row["calibration"]
            assert cal["status"] == "ok" and cal["seed"] == "2017218" and int(cal["state_bits"]) == bits
            assert (cal["heuristic"], int(cal["instance"])) == (heuristic, instance)
            assert min(int(cal[ref + "_states"]) for ref in REFERENCES) == int(cal["best_um_states"])
            calibration = dict(best_um_states=int(cal["best_um_states"]), optimal_length=int(cal["solution_length"]),
                               state_bits=bits, references=[dict(file=str(PAN / "manifest.json"),
                               sha256=read(PAN / "plan.json")["manifest_sha256"], task=row["task"])])
            cases[size].append(dict(size=size, instance=instance, heuristic=heuristic, state_bits=bits,
                                    calibration=calibration))
            continue
        references = []
        for name in REFERENCES:
            path = FRESH / f"{group:04d}_{name}/summary.csv"
            if not path.exists() or not path.with_name("validation.json").exists():
                continue
            result, = csv_rows(path)
            if result["status"] != "ok" or read(path.with_name("validation.json"))["status"] != "ok":
                continue
            assert (result["domain"], result["pancake_set"], result["benchmark_seed"]) == ("pancake", "random", "2017218")
            assert (int(result["pancake_size"]), int(result["instance"]), result["heuristic"]) == (size, instance, heuristic)
            assert int(result["logical_state_bits"]) == bits and result["algorithm"] == name
            references.append(dict(result, reference=dict(file=str(path), sha256=sha(path), algorithm=name)))
        calibration = selected(references, bits)
        if row["calibration"]:
            assert calibration and calibration["best_um_states"] == row["calibration"]["best_um_states"]
            assert calibration["optimal_length"] == row["optimal_length"]
        cases[size].append(dict(size=size, instance=instance, heuristic=heuristic, state_bits=bits,
                                source_group=group, calibration=calibration))
    for size in (14, 16, 20, 45):
        for instance in range(1 if size == 45 else 100):
            cases[size].append(dict(size=size, instance=instance, heuristic="gap" if size == 45 else "gap-1",
                                    state_bits=BITS[size], calibration=None, new_reference=True))
    for size, rows in cases.items():
        assert len(rows) == {12: 400, 14: 300, 16: 300, 20: 300, 45: 1}[size]
        assert len({(r["heuristic"], r["instance"]) for r in rows}) == len(rows)
        save(ROOT / f"pan{size}/cases.json", rows)
        print(size, Counter("new" if r.get("new_reference") else "calibrated" if r["calibration"] else "fallback"
                            for r in rows), flush=True)


def prepare_rubik():
    plan = read(RUBIK / "plan.json")
    assert plan["heuristic"] == "pdb-8c-6e-6e"
    cases = []
    for phase in ("d12", "d14", "d16", "d18", "korf"):
        source = RUBIK if phase != "korf" else KORF
        selection = read(source / f"selection/{phase}.json")
        approved = {r["candidate"]: r["calibration"] for r in selection["selected"]}
        for item in read(RUBIK / f"candidates/{phase}.json"):
            index = item["candidate"]
            calibration = approved.get(index)
            if calibration:
                calibration = dict(calibration, optimal_length=calibration["solution_length"])
            elif phase in ("d16", "d18"):
                refs = []
                for offset, name in enumerate(REFERENCES):
                    task = 3 * (index - (phase == "d16")) + offset
                    path = RUBIK / f"calibration/{phase}/{task}/result.json"
                    if not path.exists():
                        continue
                    row = read(path)
                    if row["status"] != "ok" or row["exit_code"] != 0:
                        continue
                    assert row["algorithm"] == name and row["heuristic"] == plan["heuristic"]
                    assert int(row["instance"]) == item["instance"] and int(row["logical_state_bits"]) == 69
                    assert int(row["rubik_walk_length"]) == item["walk"] and int(row["rubik_walk_seed"]) == item["seed"]
                    refs.append(dict(row, reference=dict(file=str(path), sha256=sha(path), algorithm=name)))
                calibration = selected(refs, 69)
                if calibration:
                    assert len({r["endpoint"] for r in refs}) == 1
                    calibration.update(endpoint=refs[0]["endpoint"])
            cases.append(dict(phase=phase, instance=item["instance"], candidate=index, walk=item["walk"],
                              seed=item["seed"], heuristic=plan["heuristic"], state_bits=69, calibration=calibration))
    assert len(cases) == 67 and sum(bool(c["calibration"]) for c in cases) == 45
    save(ROOT / "rubik/cases.json", cases)
    print("Rubik", Counter((c["phase"], bool(c["calibration"])) for c in cases))


def invoke(folder, args, deadline):
    folder.mkdir(parents=True, exist_ok=True)
    result = folder / "result.json"
    if result.exists():
        return read(result)
    attempt = Path(tempfile.mkdtemp(prefix="attempt-", dir=folder))
    output = attempt / "summary.csv"
    command = [str(BIN), *map(str, args), str(output)]
    save(attempt / "command.json", command)
    with (attempt / "stdout.log").open("x") as stdout, (attempt / "stderr.log").open("x") as stderr:
        rc = subprocess.run(["/usr/bin/time", "-q", "-f", "%M", "-o", str(attempt / "rss.txt"),
                             "timeout", "-k", "15s", f"{deadline}s", *command],
                            stdout=stdout, stderr=stderr).returncode
    row = dict(exit_code=rc, status={124: "timeout", 137: "killed", 3: "oom"}.get(rc, "process_error"),
               scheduler_job=f"{os.environ['SLURM_ARRAY_JOB_ID']}_{os.environ['SLURM_ARRAY_TASK_ID']}",
               attempt=str(attempt), peak_rss_kib=(attempt / "rss.txt").read_text().strip())
    if rc == 0:
        values, = csv_rows(output)
        row.update(values)
        row["endpoint"] = next(line.partition("=")[2] for line in (attempt / "stdout.log").read_text().splitlines()
                               if line.startswith(("endpoint=", "endpoint_state=")))
    save(attempt / "result.json", row)
    os.link(attempt / "result.json", result)
    return row


def pan_args(case):
    return ["pancake", case["size"], case["instance"], int(case["heuristic"].split("-")[-1])
            if "-" in case["heuristic"] else 0]


def calibrate(size, task):
    group = ROOT / f"pan{size}"
    cases = [r for r in read(group / "cases.json") if r.get("new_reference")]
    case = cases[task // 3]
    ref = REFERENCES[task % 3]
    row = invoke(group / "references" / str(task), [*pan_args(case), ref], LIMIT)
    print(size, case["instance"], ref, row["status"], flush=True)


def calibrations(size):
    group = ROOT / f"pan{size}"
    cases = read(group / "cases.json")
    index = 0
    for case in cases:
        if not case.get("new_reference"):
            continue
        refs = []
        for offset, name in enumerate(REFERENCES):
            path = group / "references" / str(index * 3 + offset) / "result.json"
            if not path.exists():
                continue
            row = read(path)
            if row["status"] == "ok":
                assert row["algorithm"] == name and int(row["state_bits"]) == case["state_bits"]
                assert row["exit_code"] == 0 and int(row["solution_length"]) > 0
                refs.append(dict(row, reference=dict(file=str(path), sha256=sha(path), algorithm=name)))
        case["calibration"] = selected(refs, case["state_bits"])
        if refs:
            assert len({r["endpoint"] for r in refs}) == 1
            case["calibration"]["endpoint"] = refs[0]["endpoint"]
        index += 1
    return cases


def budgets(cases, fallback):
    tasks = []
    for case in cases:
        cal = case["calibration"]
        for percentage in ((50, 10, 1) if cal else (None,)):
            budget = cal["best_um_states"] * case["state_bits"] * percentage // 800 if cal else fallback
            tasks.append(dict(case, percent=percentage, budget_bytes=budget,
                              budget_source="best_um" if cal else "domain_max",
                              optimal_length=cal["optimal_length"] if cal else -1))
    return tasks


def accounting_for(jobs):
    states = subprocess.check_output(["sacct", "-n", "-P", "-X", "-j", jobs,
                                      "-o", "JobID,State%32,ExitCode"], text=True)
    return {job: (state, code) for job, state, code in (r.split("|") for r in states.splitlines())}


def audit_calibration(size, job):
    folder = ROOT / f"pan{size}"
    accounting = accounting_for(job)
    results = []
    for task in range(3 if size == 45 else 300):
        path = folder / "references" / str(task) / "result.json"
        key = f"{job}_{task}"
        state, code = accounting.get(key, ("missing", ""))
        if path.exists():
            row = read(path)
            assert row["scheduler_job"] == key
            status = row["status"]
        else:
            assert state in ("OUT_OF_MEMORY", "TIMEOUT"), (key, state, code)
            status = state.lower()
        results.append(dict(job=key, state=state, exit_code=code, status=status))
    save(folder / "reference-audit.json", results)


def make_pan(size):
    cases = calibrations(size)
    pool = [r for s in SIZES for r in calibrations(s) if r["calibration"]]
    fallback = max(r["calibration"]["best_um_states"] * r["state_bits"] // 16 for r in pool)
    tasks = budgets(cases, fallback)
    save(ROOT / f"pan{size}/tasks.json", tasks)
    print(f"Pan-{size}: {len(tasks)} budget groups, fallback {fallback} bytes", flush=True)


def make_rubik():
    cases = read(ROOT / "rubik/cases.json")
    for case in cases:
        if case["phase"] != "korf" or case["calibration"]:
            continue
        path = RETRIES / f"attempts/768/korf-{case['instance']}/result.json"
        if not path.exists() or read(path)["status"] != "ok":
            continue
        row = read(path)
        assert row["algorithm"] == "mm" and int(row["logical_state_bits"]) == 69
        case["calibration"] = selected([dict(row, reference=dict(file=str(path), sha256=sha(path)))], 69)
        case["calibration"]["endpoint"] = row["endpoint"]
    fallback = max(r["calibration"]["best_um_states"] * 69 // 16 for r in cases if r["calibration"])
    for group in ("sweep", "korf"):
        subset = [r for r in cases if (r["phase"] == "korf") == (group == "korf")]
        tasks = budgets(subset, fallback)
        save(ROOT / f"{group}/tasks.json", tasks)
        print(group, len(tasks), "budget groups, fallback", fallback, flush=True)


def search(group, index):
    pan = group.startswith("pan")
    arms = ARMS if index % 2 == 0 else reversed(ARMS)
    if not pan:
        index, arm = divmod(index, len(ARMS))
        arms = [ARMS[arm]]
    case = read(ROOT / group / "tasks.json")[index]
    args = pan_args(case) if pan else ["rubik", PDB, case["instance"], case["walk"], case["seed"]]
    deadline = 172800 if group == "korf" else LIMIT
    budget = case["budget_bytes"]
    for bloom, f2f in arms:
        folder = ROOT / group / "runs" / str(index) / f"bloom{bloom}-f2f{f2f}"
        capacity = (budget - budget * bloom // 100) * 8 // case["state_bits"]
        if capacity == 0 or (bloom and budget < 2):
            folder.mkdir(parents=True, exist_ok=True)
            if not (folder / "result.json").exists():
                save(folder / "result.json", dict(status="budget_too_small"))
            continue
        row = invoke(folder, [*args, budget, case["optimal_length"], bloom, f2f, 42 if pan else 20260824], deadline)
        if row["status"] in ("ok", "path_verified"):
            assert int(row["exact_capacity"]) == capacity and int(row["peak_exact_states"]) <= capacity
            assert int(row["logical_budget_bytes"]) == budget and int(row["state_bits"]) == case["state_bits"]
            assert int(row["filter_bytes"]) == budget * bloom // 100
            assert 0 < float(row["time"]) <= deadline and math.isfinite(float(row["time"]))
            assert (row["status"] == "ok") == (case["optimal_length"] >= 0)
            if case["calibration"] and "endpoint" in case["calibration"]:
                assert row["endpoint"] == case["calibration"]["endpoint"]
            if bloom:
                trace = csv_rows(Path(row["attempt"]) / "summary.csv.convergence.csv")
                assert trace and all(0 <= float(t["fill_ratio"]) <= 1 and 1 <= int(t["k_hashes"]) <= 16
                                     and 0 <= int(t["type_index"]) < int(t["type_count"]) for t in trace)
            else:
                assert row["forward_bloom_scans"] == row["backward_bloom_scans"] == "0"
        print(group, index, bloom, f2f, row["status"], flush=True)


def collect(group, jobs):
    folder = ROOT / group
    tasks = read(folder / "tasks.json")
    accounting = accounting_for(jobs)
    arrays = jobs.split(",")
    rows = []
    for index, case in enumerate(tasks):
        for bloom, f2f in ARMS:
            path = folder / "runs" / str(index) / f"bloom{bloom}-f2f{f2f}/result.json"
            task = index if group.startswith("pan") else index * len(ARMS) + ARMS.index((bloom, f2f))
            array, local = divmod(task, 1000)
            job = f"{arrays[array]}_{local}"
            result = read(path) if path.exists() else {"status": "missing_result"}
            assert result.get("scheduler_job", job) == job
            result["scheduler_job"] = job
            state, code = accounting.get(job, ("missing", ""))
            rows.append(dict(case, **result, bloom_budget_percent=bloom, f2f=f2f,
                             scheduler_state=state, scheduler_exit=code))
    with (folder / "summary.csv").open("x", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=sorted(set().union(*(r.keys() for r in rows))))
        writer.writeheader()
        writer.writerows(rows)
    counts = Counter(r["status"] for r in rows)
    save(folder / "audit.json", dict(jobs=jobs, statuses=counts, rows=len(rows)))
    print(group, dict(counts), flush=True)


if __name__ == "__main__":
    operation, *args = sys.argv[1:]
    if operation == "prepare":
        prepare_pan()
        prepare_rubik()
        make_pan(12)
    else:
        assert sha(BIN) == (ROOT / "smoke.ok").read_text().split()[0]
        if operation == "calibrate":
            calibrate(int(args[0]), int(args[1]))
        elif operation == "prepare-pan":
            audit_calibration(int(args[0]), args[1])
            make_pan(int(args[0]))
        elif operation == "prepare-rubik":
            make_rubik()
        elif operation == "search":
            search(args[0], int(args[1]))
        elif operation == "collect":
            collect(*args)
        else:
            raise ValueError(operation)
