#!/usr/bin/env bash
set -euo pipefail
set -o noclobber
cd /home/omerpr/BiHS-Bloom
root=results/unified-domains/stp
stage="$root/stage.sbatch"

submit() {
    local key=$1 response job
    shift
    if [[ -s "$root/$key.job" ]]; then
        cat "$root/$key.job"
        return
    fi
    response=$(sbatch --parsable --partition=main --nodes=1 --ntasks=1 --cpus-per-task=1 "$@") || return
    job=${response%%;*}
    [[ $job =~ ^[0-9]+$ ]] || return 1
    printf '%s\n' "$job" > "$root/$key.job" || return
    printf '%s\n' "$job"
}

normal=$(submit normal --job-name=domains-stp-normal --array=0-290 --mem=64G --time=02:10:00 \
    --output=logs/unified_domains_stp_normal_%A_%a.out --error=logs/unified_domains_stp_normal_%A_%a.err "$stage" run normal)
printf 'Normal array %s\n' "$normal"
high=$(submit high --job-name=domains-stp-high --array=0-8 --mem=128G --time=02:10:00 \
    --output=logs/unified_domains_stp_high_%A_%a.out --error=logs/unified_domains_stp_high_%A_%a.err "$stage" run high)
printf 'High-memory array %s\n' "$high"
collector=$(submit collector --job-name=domains-stp-collect --mem=4G --time=00:15:00 \
    --dependency="afterany:$normal:$high" \
    --output=logs/unified_domains_stp_collect_%j.out --error=logs/unified_domains_stp_collect_%j.err "$stage" collect "$normal" "$high")
printf 'Collector %s\n' "$collector"
