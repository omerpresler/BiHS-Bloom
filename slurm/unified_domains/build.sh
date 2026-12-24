#!/usr/bin/env bash
set -eo pipefail
cd /home/omerpr/BiHS-Bloom
module load anaconda/anaconda
source "$(conda info --base)/etc/profile.d/conda.sh"
conda activate bihs-build
set -u
root=results/unified-domains
source_dir="$PWD/$root/source"
if [[ ! -d "$source_dir" ]]; then
    while read -r digest file; do
        if [[ $file == source/* ]]; then
            install -D -m644 "src/paper/${file#source/}" "$root/$file"
        fi
    done < "$root/source.sha256"
fi
(cd "$root" && sha256sum -c source.sha256)
mkdir "$root/bin" "$root/reference"
cp src/generic/MM.h src/algorithms/AStarOpenClosed.h "$root/reference/"
python3 -B "$root/widen_counts.py" "$root/reference"
sha256sum "$root/reference/"*.h > "$root/reference.sha256"
make -C src/build/SFML/paper/unified_idths_bloom OPENGL=STUB \
    CXX="g++ -O3 -I$PWD/$root/reference" NAME=unified_domains_v1 \
    VPATH="$source_dir $PWD/src" SRC_CPP=unified_idths_bloom/DomainDriver.cpp \
    release > "$root/build.log" 2>&1 || { grep -E 'error:|undefined reference' "$root/build.log" | head -30; exit 1; }
grep -m 1 '^g++ -O3 .* -c ' "$root/build.log"
install -m755 src/bin/release/unified_domains_v1 "$root/bin/domains"
sha256sum "$root/bin/domains" > "$root/binary.sha256"
file "$root/bin/domains"
python3 -B "$root/smoke.py"
