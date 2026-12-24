#!/usr/bin/env bash
set -eo pipefail
cd /home/omerpr/BiHS-Bloom
module load anaconda/anaconda
source "$(conda info --base)/etc/profile.d/conda.sh"
conda activate bihs-build
set -u
export OMP_NUM_THREADS=1 OPENBLAS_NUM_THREADS=1 MKL_NUM_THREADS=1
if [[ $1 == run ]]; then
    set -- "$@" "${SLURM_ARRAY_TASK_ID:?}"
fi
exec srun --ntasks=1 --cpus-per-task=1 --cpu-bind=none --unbuffered \
    python3 -B results/unified-domains/stp/campaign.py "$@"
