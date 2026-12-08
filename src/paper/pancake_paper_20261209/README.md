# Pan-12 convergence fallback source

This project is the sealed candidate source for the 9 December 2026 Pan-12
rerun. It starts from the source of the 7 December Pan-12 campaign. The driver
explicitly enables `EnableConvergenceFallback(20, 8)` for BiHS-Bloom; all
instance generation, calibrated logical byte budgets, heuristics, F2F arms,
IDTHS behavior, and CSV fields stay the same.

After 20 unresolved whole-frontier refinements, BiHS-Bloom releases the live
half-budget filter and searches eight fresh hash partitions. If one partition
still has not reached ordinary recovery after 20 scans, it uses the existing
exact batching path for that partition. Every partition is checked, and exact
state equality and path validation remain required. The existing mode remains
available when the fallback is not enabled.

The campaign manifest, binary checksum, run records, and report are stored in
the separate `Bihs-Bloom-reports` repository under
`campaigns/pancake12-fixed-20261209/`. The earlier Pan-12 campaign and its
diagnostic traces remain there unchanged.
