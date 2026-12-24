#!/usr/bin/env bash
set -eo pipefail
cd /home/omerpr/BiHS-Bloom
module load anaconda/anaconda
source "$(conda info --base)/etc/profile.d/conda.sh"
conda activate bihs-build
set -u
export OMP_NUM_THREADS=1 OPENBLAS_NUM_THREADS=1 MKL_NUM_THREADS=1
root=results/unified-domains
case "$1" in
    search) command=(python3 -B "$root/domains.py" search "$2" "$((SLURM_ARRAY_TASK_ID + $3))") ;;
    calibrate) command=(python3 -B "$root/domains.py" calibrate "$2" "$SLURM_ARRAY_TASK_ID") ;;
    advance) command=(bash "$root/submit.sh" "$@") ;;
    *) exit 2 ;;
esac
exec srun --ntasks=1 --cpus-per-task=1 --cpu-bind=none --unbuffered "${command[@]}"
