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

Read-only status commands from the cluster's repository root

```bash
squeue -u omerpr -h -r -o "%F %j %T %r" | sort | uniq -c
cd results/unified-domains
ls -d *.job */audit.json */reference-audit.json
cat */audit.json
```

For an active stage, count only `runs/*/*/result.json` for Pancake/Rubik or `runs/*/*/*/result.json` for STP. The nested `attempt-*` copies duplicate the canonical records. A Pancake or STP task normally runs four searches. Rubik tasks run one search each. The collectors in `slurm/unified_domains/submit.sh` submit the next stage. Keep older jobs separate from this campaign.

Last verified snapshot on the cluster, 26 December 2026

| Stage | Solved | Timed out | Budget skips |
|---|---:|---:|---:|
| STP | 966 | 234 | 0 |
| Pancake-12 | 4594 | 0 | 206 |
| Pancake-14 | 3542 | 0 | 58 |
| Pancake-16 | 3578 | 16 | 6 |

Pancake-20 array `25967529` was running, with collector `25967530` waiting. All 300 Gap-1 reference runs passed. The plan has 3,512 searches including 44 fallback searches on 11 Gap-2 instances. Next is one random Pancake-45 Gap pilot, then Rubik walks and Korf cubes. Verify current results before quoting these counts.

## Search and comparison rules

- Use the shared implementation in `src/paper/unified_idths_bloom/`. The original drivers are in `src/paper/stp_bihs_bloom/`. Preserve them. The unified runner uses the same traversal and bound loop, with explicit split and exact matching policies. See the unified README and the actual campaign scripts.
- IDTHS uses 0% Bloom, min_items zero, whole-round split, and legacy matching with depth pruning and rejected candidate costs for the next bound. Bloom uses a 50% filter allocation, first-scan split and fixed-depth matching for −F2F, whole-round split and legacy matching for +F2F. Both algorithms run with F2F off and on. The campaign compares these configured variants. A filter-only ablation requires holding the other policies constant.
- Preserve deterministic fingerprints, full-state equality for exact intersections and validated paths. For Pancake-45, the permutation rank exceeds 64 bits. The calibration runner interns full permutations with equality. Keep F2F calculations gated by the flag.
- Calibrate independently for the exact instance and heuristic. Best UM is the smallest valid state count among successful A*, reverse A*, and MM references with consistent solution lengths. One successful reference suffices. Exclude calibration and queue time from search metrics. Use 50%, 10%, and 1% of best UM. Preserve the STP legacy rounding and the Pancake/Rubik floor of logical bytes. Ignore container overhead in logical budgets. Keep process RAM separate.
- This campaign has an explicit fallback exception when every calibration fails. The implemented fallback is one budget equal to the largest calibrated 50% logical budget in the domain. It is applied once to all four configurations. Pancake-20 uses 1,175,961,529 bytes for these cases. Rubik gets 256 GiB process RAM per job. The actual logical fallback is computed separately. The user referred to a memory limit, so confirm the intended meaning before changing the policy. Keep fallback cases separate from calibrated percentage tables.
- A budget skip occurs when the exact table cannot hold a state after the split. The 270 completed Pancake skips were all at 1%. They were unrelated to calibration failures. For example, Pancake-14 instance 0 with Gap had 8 bytes at 1%. Bloom retains 4 exact bytes, fewer than the required 37 bits. IDTHS can fit one state.
- STP uses Korf-100 with Manhattan and a 1,800-second deadline. Pancake uses 100 random instances per size and heuristic, with Gap through Gap-3 for size 12 and Gap, Gap-1, Gap-2 for 14, 16 and 20. Exclude Pancake-12 FG2. Rubik uses the 8c/6e/6e PDB and 12, 14, 16, 18-move walks plus ten Korf cubes. Walk length alone does not establish optimal solution length. Pancake and Rubik walks have 43,200-second deadlines. Korf cubes have 172,800 seconds.

## Paper tables

Run `python -B generate_paper_tables.py` from the checkout. It reads verified report exports and completed unified collectors under `results/unified-domains/`. Use `--unified PATH` for a local mirror. Copy each completed stage's `audit.json`, `summary.csv`, and `plan.json` (STP) or `tasks.json` (Pancake/Rubik) from the cluster without changing originals. The generator reads local files and does not fetch the cluster itself.

The latest generated `tables/runtime_overall.tex` has 43 rows and four arithmetic means per row. It used the new STP, Pancake-12 and Pancake-14 collectors, earlier verified Pancake-16/20 data, and audited Rubik results. Refresh with completed collectors when requested. Preserve the coverage and paired tables and all other calculated CSV statistics. Use independent per-arm means, assign genuine search timeouts their configured deadlines, exclude budget skips, uncalibrated cases and execution failures, and retain full precision until display. Show three significant digits in ms below one second and seconds otherwise. Bold the lower unrounded mean in each F2F pair. Never round the stored runtimes.

## Suggested first message

Read HANDOFF.md and continue the BiHS-Bloom thesis work. Check the live Slurm campaign and tell me the current status.
