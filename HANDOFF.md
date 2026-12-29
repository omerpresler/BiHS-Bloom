# BiHS-Bloom thesis handoff

This file records the current research decisions and where to find the results. Use it with `AGENTS.md` and the user's latest request. The existing campaign is already scheduled. Check its status before taking any action.

## Project and workspace

- Omer is comparing BiHS-Bloom with IDTHS (IDBiHS-Trans) for a master's thesis on memory-bounded bidirectional heuristic search. The comparison should isolate algorithmic choices from implementation optimizations.
- GitHub repository `omerpresler/BiHS-Bloom`, branch `PDB-refactor`. Commit `60a831e8` contains the table generator and overall table. Commit `fe42d827` contains the multi-domain runner and campaign scripts. Commit `e85f2a39` contains the earlier unified STP changes.
- The report is a separate repository `omerpresler/Bihs-Bloom-reports`, branch `main`, commit `4d875b3` at handoff. It belongs inside the checkout as `Bihs-Bloom-reports/`. After verified report edits, commit only the requested files and push to `origin/main` in that repository. Check both repositories for local changes first.
- The Windows checkout has local changes and untracked results and tables. Git transfers committed files only. On another computer, fetch the completed collector exports before regenerating tables.
- The Slurm host is reached through SSH alias `bgu-slurm`, working directory `/home/omerpr/BiHS-Bloom`. Configure access on the second PC using your own account. The existing jobs continue on the cluster independently of either PC.

## Active experiments

The campaign already runs automatically in domain order. Check current status before answering status questions. Use the repo's `.agents/run-bihs-slurm` and `.agents/review-bihs-logs` instructions. The user authorized the `main` partition for this campaign, one run per configuration, no percentage throttles. Show exact job commands before submission. Never run expensive searches on the login node. Only cancel on explicit request.

For a status request, run this read-only check from the Mac terminal. It finds the current campaign by job name and reads the live cluster files. Use the dated snapshot below only for context.

```bash
ssh bgu-slurm 'bash -s' <<'REMOTE'
cd /home/omerpr/BiHS-Bloom/results/unified-domains || exit 1
date -Is
squeue -u omerpr -h -r -o "%F %j %T %r" | grep ' domains-' | sort | uniq -c
python3 -B - <<'PY'
import json
from collections import Counter
from pathlib import Path

for receipt in sorted([*Path('.').glob('*.job'), *Path('stp').glob('*.job')]):
    print(receipt, receipt.read_text().strip())
for audit in sorted(Path('.').glob('*/audit.json')):
    print(audit.parent, json.loads(audit.read_text())['statuses'])
for plan_file in sorted(Path('.').glob('*/tasks.json')) + [Path('stp/plan.json')]:
    stage = plan_file.parent
    folder = stage / 'runs'
    if (stage / 'audit.json').exists():
        continue
    plan = json.loads(plan_file.read_text())
    if stage.name == 'stp':
        counts = Counter(json.loads(p.read_text())['status']
                         for p in folder.glob('*/*/*/result.json'))
        print(stage, sum(counts.values()), '/', plan['expected_searches'], counts)
        continue
    tasks = plan
    planned = Counter((t.get('phase', t['heuristic']), t['budget_source']) for t in tasks)
    counts = Counter()
    for p in folder.glob('*/*/result.json'):
        task = tasks[int(p.parent.parent.name)]
        key = (task.get('phase', task['heuristic']), task['budget_source'])
        counts[key, json.loads(p.read_text())['status']] += 1
    for key, groups in planned.items():
        outcomes = {s: n for (k, s), n in counts.items() if k == key}
        print(stage, *key, sum(outcomes.values()), '/', 4 * groups, outcomes)
for refs in sorted(Path('.').glob('pan*/references')):
    if not (refs.parent / 'reference-audit.json').exists():
        print(refs, Counter(json.loads(p.read_text())['status'] for p in refs.glob('*/result.json')))
PY
REMOTE
```

The nested `attempt-*` copies duplicate the canonical records. A Pancake or STP task normally runs four searches. Rubik tasks run one search each. Report the number of searches separately from Slurm tasks. Count `path_verified` separately from `ok` because the fallback cases lack a calibrated optimal length. The collectors in `slurm/unified_domains/submit.sh` submit the next stage. If the queue is empty before the final `korf/audit.json` appears, check the last collector ID in its `.job` receipt with `sacct -X -j JOB_ID -o JobID,State,ExitCode` and read its logs under `/home/omerpr/BiHS-Bloom/logs/`.

Last verified snapshot on the cluster, 26 December 2026 at 18:14 UTC+2

| Stage | Solved | Timed out | Budget skips | Planned searches |
|---|---:|---:|---:|---:|
| STP | 966 | 234 | 0 | 1200 |
| Pancake-12 | 4594 | 0 | 206 | 4800 |
| Pancake-14 | 3542 | 0 | 58 | 3600 |
| Pancake-16 | 3578 | 16 | 6 | 3600 |
| Pancake-20 | 1298 | 0 | 0 | 3512 |

Pancake-20 array `25967529` had 43 tasks running and 527 waiting on the per-user memory limit. Collector `25967530` was waiting for the array. Gap finished all 1,200 searches. Gap-2 finished 98 of 1,112, with all 44 fallback searches still outstanding. Gap-1 passed all 300 reference runs and had 1,200 searches remaining. Next is one random Pancake-45 Gap pilot, then Rubik walks (`sweep`) and Korf cubes (`korf`).

## Search and comparison rules

- Use the shared implementation in `src/paper/unified_idths_bloom/`. The original drivers are in `src/paper/stp_bihs_bloom/`. Preserve them. The unified runner uses the same traversal and bound loop, with explicit split and exact matching policies. See the unified README and the actual campaign scripts.
- IDTHS uses 0% Bloom, min_items zero, whole-round split, and legacy matching with depth pruning and rejected candidate costs for the next bound. Bloom uses a 50% filter allocation, first-scan split and fixed-depth matching for −F2F, whole-round split and legacy matching for +F2F. Both algorithms run with F2F off and on. The campaign compares these configured variants. A filter-only ablation requires holding the other policies constant.
- Preserve deterministic fingerprints, full-state equality for exact intersections and validated paths. For Pancake-45, the permutation rank exceeds 64 bits. The calibration runner interns full permutations with equality. Keep F2F calculations gated by the flag.
- Calibrate independently for the exact instance and heuristic. Best UM is the smallest valid state count among successful A*, reverse A*, and MM references with consistent solution lengths. One successful reference suffices. Exclude calibration and queue time from search metrics. Use 50%, 10%, and 1% of best UM. Preserve the STP legacy rounding and the Pancake/Rubik floor of logical bytes. Ignore container overhead in logical budgets. Keep process RAM separate.
- This campaign has an explicit fallback exception when every calibration fails. The implemented fallback is one budget equal to the largest calibrated 50% logical budget in the domain. It is applied once to all four configurations. Pancake-20 uses 1,175,961,529 bytes for these cases. Rubik gets 256 GiB process RAM per job. The actual logical fallback is computed separately. The user referred to a memory limit, so confirm the intended meaning before changing the policy. Keep fallback cases separate from calibrated percentage tables.
- A budget skip occurs when the exact table cannot hold a state after the split. The 270 completed Pancake skips were all at 1%. They were unrelated to calibration failures. For example, Pancake-14 instance 0 with Gap had 8 bytes at 1%. Bloom retains 4 exact bytes, fewer than the required 37 bits. IDTHS can fit one state.
- STP uses Korf-100 with Manhattan and a 1,800-second deadline. Pancake uses 100 random instances per size and heuristic, with Gap through Gap-3 for size 12 and Gap, Gap-1, Gap-2 for 14, 16 and 20. Exclude Pancake-12 FG2. Rubik uses the 8c/6e/6e PDB and 12, 14, 16, 18-move walks plus ten Korf cubes. Walk length alone does not establish optimal solution length. Pancake and Rubik walks have 43,200-second deadlines. Korf cubes have 172,800 seconds.

## Paper tables

For the unified Pancake-20 campaign only, count the IDTHS −F2F OOM on Gap-2 instance 70 at 50% as a 43,200-second timeout in the paper. Slurm task `25967529_498` recorded a memory kill and three successful searches with verified length 19. Preserve the original OOM record and the three measured times. The generator applies this exception after checking the raw audit. Other execution failures remain excluded.

Run `python -B generate_paper_tables.py` from the checkout. It reads verified report exports and completed unified collectors under `results/unified-domains/`. Use `--unified PATH` for a local mirror. Copy each completed stage's `audit.json`, `summary.csv`, and `plan.json` (STP) or `tasks.json` (Pancake/Rubik) from the cluster without changing originals. The generator reads local files and does not fetch the cluster itself.

The latest generated `tables/runtime_overall.tex` has 43 rows and four arithmetic means per row. It used the new STP, Pancake-12 and Pancake-14 collectors, earlier verified Pancake-16/20 data, and audited Rubik results. Refresh with completed collectors when requested. Preserve the coverage and paired tables and all other calculated CSV statistics. Use independent per-arm means, assign genuine search timeouts their configured deadlines, exclude budget skips, uncalibrated cases and execution failures, and retain full precision until display. Show three significant digits in ms below one second and seconds otherwise. Bold the lower unrounded mean in each F2F pair. Never round the stored runtimes.

## Suggested first message

Read HANDOFF.md and continue the BiHS-Bloom thesis work. Check the live Slurm campaign and tell me the current status.
