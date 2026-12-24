#!/usr/bin/env bash
set -euo pipefail
set -o noclobber
cd /home/omerpr/BiHS-Bloom
root=results/unified-domains
stage="$root/stage.sbatch"
runner=(python3 -B "$root/domains.py")

submit() {
    local key=$1 response job
    shift
    if [[ -s "$root/$key.job" ]]; then
        cat "$root/$key.job"
        return
    fi
    response=$(sbatch --parsable --partition=main --nodes=1 --ntasks=1 --cpus-per-task=1 \
        --job-name="domains-$key" "$@") || return
    job=${response%%;*}
    [[ $job =~ ^[0-9]+$ ]] || return 1
    printf '%s\n' "$job" > "$root/$key.job" || return
    printf '%s\n' "$job"
}

dispatch() {
    local group=$1 ids=$2 job
    job=$(submit "$group-collect" --mem=4G --time=00:30:00 --dependency="afterany:${ids//,/:}" \
        --output="logs/unified_domains_${group}_collect_%j.out" --error="logs/unified_domains_${group}_collect_%j.err" \
        "$stage" advance "$group" "$ids")
    printf '%s arrays %s collector %s\n' "$group" "$ids" "$job"
}

calibrate() {
    local size=$1 last=299 job
    if [[ $size == 45 ]]; then last=2; fi
    job=$(submit "cal$size" --array="0-$last" --mem=64G --time=0-12:10:00 \
        --output="logs/unified_domains_cal${size}_%A_%a.out" --error="logs/unified_domains_cal${size}_%A_%a.err" \
        "$stage" calibrate "$size")
    dispatch "cal$size" "$job"
}

search() {
    local group=$1 count memory=64G limit=2-00:10:00 offset length job ids=""
    local -a deps=()
    if [[ -n ${2:-} ]]; then deps=(--dependency="afterok:$2"); fi
    count=$(python3 -B -c 'import json,sys; print(len(json.load(open(sys.argv[1]))))' "$root/$group/tasks.json")
    if [[ $group == sweep || $group == korf ]]; then
        memory=256G
        count=$((count * 4))
        if [[ $group == sweep ]]; then limit=0-12:10:00; fi
    fi
    ((count > 0))
    for ((offset=0; offset<count; offset+=1000)); do
        length=$((count-offset))
        if ((length > 1000)); then length=1000; fi
        job=$(submit "$group-$offset" --array="0-$((length-1))" --mem="$memory" --time="$limit" \
            "${deps[@]}" --output="logs/unified_domains_${group}_%A_%a.out" \
            --error="logs/unified_domains_${group}_%A_%a.err" "$stage" search "$group" "$offset")
        ids="${ids:+$ids,}$job"
    done
    dispatch "$group" "$ids"
}

case "$1" in
    start) search pan12 "$2" ;;
    advance)
        group=$2
        if [[ $group == cal* ]]; then
            size=${group#cal}
            "${runner[@]}" prepare-pan "$size" "$3"
            search "pan$size"
        else
            "${runner[@]}" collect "$group" "$3"
            case "$group" in
                pan12) calibrate 14 ;;
                pan14) calibrate 16 ;;
                pan16) calibrate 20 ;;
                pan20) calibrate 45 ;;
                pan45) "${runner[@]}" prepare-rubik; search sweep ;;
                sweep) search korf ;;
                korf) printf 'Campaign complete\n' ;;
                *) exit 2 ;;
            esac
        fi
        ;;
    *) exit 2 ;;
esac
