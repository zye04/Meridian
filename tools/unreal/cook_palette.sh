#!/usr/bin/env bash
# Cooks retinted copies of every cooked Megascans Trees variant
# (docs/assets.md "Megascans Trees from Unreal") beside the originals:
# assets/source/megascans/<species>-<palette name>/, selected in the game by
# --tree-palette NAME. The originals are not touched.
#
#   tools/unreal/cook_palette.sh tools/unreal/leaf-palette.json
#
# A palette with "picks" retints only those variants; with "others" too, every
# other variant links to its cook in <species>-<others>/ (cook that palette
# first), as leaf-palette-light1.json does.
set -euo pipefail
palette="$1"
root="$(cd "$(dirname "$0")/../.." && pwd)"
megascans="$root/assets/source/megascans"
cook="${MERIDIAN_COOK:-$root/build/tools/cook/meridian-cook}"
name="$(jq -r .name "$palette")"
picks="$(jq -r '(.picks // []) | join(" ")' "$palette")"
others="$(jq -r '.others // ""' "$palette")"

# The triangle budgets the originals were cooked with (docs/assets.md).
budget() {
  case "$1" in
    SM_EuropeanBeech_Field_01) echo 4000000 ;;
    SM_BlackAlder_Field_02) echo 2000000 ;;
    SM_EuropeanBeech_Forest_*) echo 1500000 ;;
    *_Sapling_*) echo 300000 ;;
    *) echo 1200000 ;;
  esac
}

for species in blackalder europeanbeech europeanhornbeam; do
  [[ -d "$megascans/$species" ]] || continue
  staging="$megascans/_unreal/$species-$name"
  python3 -I "$root/tools/unreal/retint_leaves.py" "$palette" "$megascans/_unreal/$species$(jq -r '.staging // ""' "$palette")" "$staging" \
    "${MERIDIAN_UNREAL_EXPORT:-$HOME/Downloads/unreal-export}/$species/inventory.json"
  out="$megascans/$species-$name"
  mkdir -p "$out"
  # Content-addressed encodings: sharing the originals' cache only adds files.
  [[ -e "$out/.ktx2-cache" ]] || ln -s "../$species/.ktx2-cache" "$out/.ktx2-cache"
  for variant in "$megascans/$species"/SM_*/; do
    variant="$(basename "$variant")"
    rm -rf "$out/$variant"
    if [[ -n "$picks" && " $picks " != *" $variant "* ]]; then
      [[ -n "$others" ]] && ln -s "../$species-$others/$variant" "$out/$variant"
      continue
    fi
    "$cook" --tree "$staging/$variant.gltf" "$out/$variant" --triangles "$(budget "$variant")"
  done
done
