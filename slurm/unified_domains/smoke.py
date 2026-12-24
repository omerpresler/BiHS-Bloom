from pathlib import Path
import csv
import json
import subprocess
import hashlib

root = Path(__file__).resolve().parent
binary = root / "bin/domains"
history = root.parent / "paper-20261203/pancake"
rubik = root.parent / "paper-20261212/rubik-recovery"
pdb = root.parent / "rubik_sweeps_20261024/pdb"
checks = root / "smoke"
checks.mkdir()


def run(name, args, endpoint=None):
    path = checks / (name + ".csv")
    proc = subprocess.run(["timeout", "-k", "15s", "120s", str(binary), *map(str, args), str(path)],
                          check=True, stdout=subprocess.PIPE, text=True)
    if endpoint is not None:
        assert "endpoint_state=" + endpoint in proc.stdout.splitlines()
    with path.open() as f:
        row, = csv.DictReader(f)
    assert row["status"] == "ok"
    return row


manifest = json.loads((history / "manifest.json").read_text())
for size in (12, 14, 16, 20):
    case = next(c for c in manifest if c["size"] == size and c["set"] == "random" and
                c["instance"] == 0 and c["heuristic"] == "gap" and c["ratio"] == "0.5")
    for bloom, f2f in ((0, 0), (0, 1), (50, 0), (50, 1)):
        result = run(f"p{size}-{bloom}-{f2f}", ["pancake", size, 0, 0, case["memory_budget_bytes"],
                    case["optimal_length"], bloom, f2f, 42])
        assert int(result["solution_length"]) == case["optimal_length"]
        assert int(result["peak_exact_states"]) <= int(result["exact_capacity"])
for ref in ("astar", "rev_astar", "mm"):
    result = run("p14-ref-" + ref, ["pancake", 14, 0, 1, ref])
    assert int(result["memory_items"]) > 0
    assert int(result["solution_length"]) == next(c["optimal_length"] for c in manifest if c["size"] == 14 and
              c["instance"] == 0 and c["heuristic"] == "gap")
plan = json.loads((rubik / "plan.json").read_text())
for name, digest in plan["pdb_sha256"].items():
    assert hashlib.sha256((pdb / name).read_bytes()).hexdigest() == digest
case, = json.loads((rubik / "selection/d8.json").read_text())["selected"]
cal = case["calibration"]
for bloom, f2f in ((0, 0), (0, 1), (50, 0), (50, 1)):
    result = run(f"r8-{bloom}-{f2f}", ["rubik", pdb, case["instance"], case["walk"], case["seed"],
                 cal["best_um_states"] * cal["state_bits"] // 16, cal["solution_length"], bloom, f2f, 42],
                 cal["endpoint"])
    assert int(result["solution_length"]) == 8
print("Verified 16 Pancake searches, 3 Gap-1 reference searches and 4 Rubik searches.", flush=True)
(root / "smoke.ok").write_text((root / "binary.sha256").read_text())
