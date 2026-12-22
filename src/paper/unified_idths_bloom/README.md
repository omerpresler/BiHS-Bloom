# Unified IDTHS-style and BiHS-Bloom search

Both modes run `UnifiedIDTHSBloom::GetPath` and share the bound loop, traversal, exact batching, and path recovery. The two exact matching policies select how that traversal checks candidates and proposes the next total bound.

The search uses its own copy of the Bloom filter from the archived STP experiment. This keeps the filter implementation used by the unified benchmark independent of changes to the original driver's header.

- `--bloom-budget-percent 0` gives the entire logical budget to exact states, sets `min_items` to zero, and starts exact batching immediately.
- `--bloom-budget-percent 50` allocates half the logical budget per filter. Refinement can have two filters live. Exact matching has one filter and uses the remaining half for states.
- `--split-policy bloom` uses the first scan's expansion count in each direction. With filters disabled, these are the forward materialization scan and the first opposite intersection scan.
- `--split-policy idths` uses whole-round expansion counts, including refinement, materialization, and intersection. Both policies assign the extra depth to the less expensive direction, with ties assigned forward. The C++ constructor also accepts a caller-supplied `SplitFunction`.
- `--exact-matching idths` preserves the archived IDTHS search rules. It retains duplicate entries in insertion order, tests matches at any allowed backward depth, and applies the archived depth, consistency, and F2F rules. When it prunes a candidate, it uses that candidate's cost for the next total bound. This is the default at 0% with `--split-policy idths`.
- `--exact-matching fixed` uses the original Bloom rules for a fixed meeting depth. This is the default for the filter-based modes. Set it explicitly to reproduce the earlier unified exact-only pilot.

For a filter-only ablation, keep `--split-policy`, `--exact-matching`, and `--budget-rounding` explicit and identical between runs. For a split-only ablation, change only `--split-policy`.

## Build and run STP

The runner uses the Korf-100 instances, Manhattan distance, and a matching calibration row from the archived STP parameter file. Use `--budget-rounding shared-kib` for equal total logical budgets, rounded to the nearest KiB with a minimum of 1 KiB. Exact-only IDTHS defaults to `--budget-rounding legacy-idths`. The archived driver floored the nominal state limit and scanned after adding one more state. The unified runner includes that last state in its reported capacity and allocates enough logical bytes for it. Use the external watchdog for a timed experiment. Calibration runs separately.

```bash
make -C src/build/SFML/paper/unified_idths_bloom OPENGL=STUB
params=Bihs-Bloom-reports/data/stp-20261202/params.csv
runner=src/bin/release/unified_idths_bloom

timeout -k 15s 1800s "$runner" --instance 54 --params-input "$params" \
  --budget-percent 50 --bloom-budget-percent 0 --split-policy idths --f2f 1 \
  --exact-matching idths --budget-rounding legacy-idths \
  --summary-output exact.csv --bounds-output exact-bounds.csv

timeout -k 15s 1800s "$runner" --instance 54 --params-input "$params" \
  --budget-percent 50 --bloom-budget-percent 50 --split-policy idths --f2f 1 \
  --exact-matching fixed --budget-rounding shared-kib \
  --summary-output bloom.csv --bounds-output bloom-bounds.csv
```

The summary includes the calibration input, derived logical budget, filter bytes, exact capacity, solution length, and scan counts. The optional bounds CSV records both the first-scan and whole-round expansion counts. Use `--bloom-seed` to repeat the filter sequence. The unified runner retains and validates paths for both matchers, so matching the legacy search decisions does not imply identical implementation timings.

## Slurm campaign

The launch scripts in `slurm/unified_stp_full/` define the 1,200-search rerun. The cluster campaign lives in `results/unified-stp-full/` and contains those scripts, a copy of the archived STP calibration parameters, and the checksummed binary from Slurm pilot `25802398`. The driver records both +F2F and −F2F at 0% and 50% Bloom allocation with the same matching policy and logical budget. The collector writes `summary.csv` and `audit.json` once the two arrays finish.
