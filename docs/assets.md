# Assets

`assets/` holds what the game loads and nothing else, and is not in git. Everything unused was deleted on 24 December 2026, the
old trees and their downloads too; new ones are chosen one by one and must earn their place.

| Folder | What |
|---|---|
| `terrain/` | the valley's heights |
| `rock/` | scanned surfaces: cliff, scree, soil, sand, turf, needles, twigs. `meadow-soil-litter` is made of two: Poly Haven's Brown Mud Dry (CC0) under the stalks of `dried-grass-pjwhw0`, both kept as its sources |
| `stones/` | stones of the cliff's rock, and river stones |
| `bilberry_*`, `dead_shrubs_*`, `lingonberry_*` | low shrubs. `*_nonUE.gltf` is the whole scan, the others are made from it (`tools/plants/make-plant.py`) |
| `polyhaven_grass/` | the low grass, green and dry: `scan.gltf` is Poly Haven's Grass Medium 02 (CC0), the others are made from it |
| `mountain_brome/` | the tall grass over it, grown by us in Poly Haven's blades and seed heads (`tools/plants/grow-grass.py`) |
| `grass_clumps_*` | the grass before, from Quixel: named by nothing any more, kept until the owner has walked through the new one |
| `trees/engelmann-spruce/` | our own spruce: 21 shapes and its fallen wood (`tools/trees/`) |
| `surveys/` | real trees of the valley, counted from laser heights: a yardstick, no place uses them |
| `clouds/` | links to the grown clouds in `~/.cache/meridian-clouds` (`tools/clouds/README.md`) |
| `cooked/` | what the game made from all this to start faster; may be deleted, it is made again |
| `scale-test/` | a figure of 1.80 m, to judge sizes: `--lone-tree scale-test/person.gltf X Z` |

Where each came from, and its licence, stands in its file in `content/kinds/` and `content/places/`. An asset that no file there
names doesn't belong here.

# How plants and trees are made

- **Spruces** are grown by us: `tools/trees/make-species.py tools/trees/species/engelmann-spruce.json OUTDIR` (some ten minutes), fallen wood with `fallen.py`; needles and bark are scans. Every tool says at its top how it is used.
- **Ground of the meadow**: `tools/ground/polyhaven-ground.py brown_mud_dry 1.3 OUT.surface` fetches the soil, `tools/ground/lay-litter.py SOIL LITTER OUT.surface` lays old stalks on it.
- **Low plants**: `tools/plants/make-plant.py tools/plants/species/NAME.json OUT.gltf` puts scans together and makes them for every distance. The scans' pictures are read from `~/Projects/dev/meridian-research/materials/`, those of the grass from `~/.cache/meridian-grass/`.
- **Tall grass**: `tools/plants/blade-skins.py tools/plants/species/grass-skins.json ~/.cache/meridian-grass/skins.png` lays scanned blades and seed heads on one sheet, `tools/plants/grow-grass.py tools/plants/species/NAME.json OUTDIR` grows a plant that wears them.

# How bought trees would get in

None are in use. This is what we know about the two ways a tree model becomes one the engine reads (glTF with KTX2
textures): from Unreal's Megascans packs (`tools/unreal/`), and from USD files (`tools/usd2gltf/`). The packs' licences may allow
them in Unreal only: check first.

```bash
tools/usd2gltf/setup.sh && tools/usd2gltf/.venv/bin/python -I tools/usd2gltf/usd2gltf.py in.usd out.gltf
./build-release/tools/cook/meridian-cook --tree in.gltf OUTDIR --triangles N [--bark-texture DIR]
```

## Megaplants textured from Megascans scans (no Unreal)

```bash
python3 -I tools/usd2gltf/texture_tree.py _usd/<tree>.gltf _textured/<tree>_tex.gltf \
  --leaf-atlas _extract/<atlas>_4k --bark _extract/<bark>_4k_ue_high/Textures [--atlas-leaves 0,1]
./build/tools/cook/meridian-cook --tree _textured/<tree>_tex.gltf <tree>_tex --triangles 4000000
```

(paths under `assets/source/megascans/`). Each leaf piece is fitted onto one leaf of the atlas (petiole
down, `--atlas-leaves` picks atlas leaves, 0 = largest), UVs welded per
position; the wood gets the bark's B/N/ORM. Leaf atlases and barks are Megascans downloads (`*_4k.zip`).

## Textured Megaplants trees from Unreal

The Megaplants' textures (leaf atlases with opacity, normal, roughness,
translucency, bark) exist only in their Unreal assets, which are presets
of the Procedural Vegetation Editor (PVE, Experimental). One-time setup
in Unreal Engine 5.7+ (Linux editor):

1. Create an empty project. Edit > Plugins: enable "Procedural Vegetation
   Editor" (restart). Project Settings: enable "Nanite Foliage
   (Experimental)" (restart).
2. On fab.com, add the Megaplants (beech first) to your Library; in the
   editor, open the Fab window and add them to the project.
3. Open the beech preset in the PVE and generate/bake a variant (static or
   skeletal output). Optionally drag one tree into the open level: if the
   tree is an assembly of placed branch meshes, the script reads their
   placements from the level.
4. Diagnostics first (writes only `inventory.json` and the log), in the
   editor's Output Log, Python mode:
   `py /home/zye/Projects/dev/meridian/tools/unreal/export_trees.py --folder /Game/<pack folder> --species beech --inventory-only`
5. Then the export, the same command without `--inventory-only`:
   `~/Downloads/unreal-export/beech/` gets `<asset>.gltf` (+ .bin, PNG
   textures), `textures/*.png` (every texture the materials reference),
   `manifest.json` (meshes, triangle counts, material slots, textures by
   role: base colour, normal, ORM/roughness, translucency, opacity),
   `placements.json` (only for placed instanced meshes) and
   `export_log.txt`. Headless:
   `UnrealEditor <project>.uproject -run=pythonscript -script="<path>/export_trees.py --folder /Game/<pack folder> --species beech"`.

For the Megascans Trees packs (static meshes, card leaves) the script has
run end to end; see "Megascans Trees from Unreal" below. Wind (Dynamic
Wind: skeletal bones and weights) is listed in the inventory, not
exported.

Cook (the glTF is meters, Y up; one mesh or an unflattened assembly):

```bash
./build/tools/cook/meridian-cook --tree ~/Downloads/unreal-export/beech/<asset>.gltf assets/source/megascans/<name> --triangles 4000000
```

`--bark-texture` is only needed when the wood material has no texture of
its own.

If glTF export fails, `usd2gltf.py` also reads a USD export with
textures (UsdPreviewSurface inputs connected to UsdUVTexture files); FBX
would need a new dependency (assimp via FetchContent), not added.

## Megascans Trees from Unreal (Black Alder, European Beech, European Hornbeam)

The Megascans Trees packs on Fab (Black Alder, European Beech, Hornbeam,
...) are Unreal-only: Nanite static meshes with card leaves on an 8K
atlas, a tiling bark, a unique trunk-base texture and "decoration" cards
(lichen, knots), all on `MA_Foliage` (`/Game/MSPresets`). Per pack:
`Geometry/SimpleWind/SM_<Pack>_{Field,Forest,Sapling,Seedling}_NN` (use
these; `PivotPainter/*_PP` are the same meshes with wind pivots),
`Materials/SimpleWind/MI_*`, `Textures/{TwoSided/Summer,Tileable,Trunk/Trunk_NN,Decoration}`.

1. In the editor, add the pack from Fab to the project (it lands in
   `/Game/<Pack>`; `ls "~/Documents/Unreal Projects/<project>/Content"`).
   Nothing in the project is modified or saved by the export, and it runs
   headless next to an open editor (~1 min startup, ~10 s per 8K texture):

   ```bash
   ~/Apps/UnrealEngine/Engine/Binaries/Linux/UnrealEditor-Cmd "<project>.uproject" -run=pythonscript \
     -script="$PWD/tools/unreal/export_trees.py --folder /Game/<Pack>/Geometry/SimpleWind --species <species>" \
     -unattended -nosplash -nop4 -RenderOffscreen
   ```

   `<species>` is the lower-case pack name (`blackalder`,
   `europeanbeech`, `europeanhornbeam`). Output in
   `~/Downloads/unreal-export/<species>/`: one glTF per mesh (geometry,
   meters, Y up; material baking does nothing headless, so it is off),
   `textures/*.png` (the Summer set of the pack's own textures: the PNG
   exporter crashes the editor on engine float textures such as
   PivotPainter's, so `/Engine` textures, Winter parameters and the
   Impostor slot are skipped), `manifest.json` (slots per mesh with their
   textures), `inventory.json` (material parameters, texture settings
   including Unreal's colour adjustments).
2. `cook_ready.py` packs bark as a glTF ORM (occlusion from the Mask's G, roughness from its R). It skips a `*_orm.png` that
   exists: delete those to have them written again.
3. Cook-ready glTFs, then the tree cook (texture encodings are cached in
   `assets/source/megascans/<species>/.ktx2-cache`, so a pack's variants
   share them; the first tree takes ~90 s, the rest ~20 s):

   ```bash
   python3 -I tools/unreal/cook_ready.py ~/Downloads/unreal-export/<species> assets/source/megascans/_unreal/<species> [SM_... ...]
   ./build/tools/cook/meridian-cook --tree assets/source/megascans/_unreal/<species>/SM_<Pack>_Forest_01.gltf \
     assets/source/megascans/<species>/SM_<Pack>_Forest_01 --triangles 1000000
   ```

   (one cook per kept variant; seedlings are skipped). The cook traces
   the leaf cards' alpha into opaque leaf geometry (`Traced leaf
   material` lines; decisions.md "Tree leaves as opaque geometry"); the
   decoration cards transmit nothing and stay alpha-tested cards (glTF
   MASK at the source cutoff). Kept variants and budgets (`--triangles`), 30 trees, 28.7M
   triangles: Forest 1.2M (beech 1.5M), Field 1.2M (beech Field_01 4M,
   alder Field_02 2M), Sapling 0.3M; alder Forest 01 03 04 06 08, Field
   01 02 04, Sapling 02 05 06; beech Forest 01 03 05 06 08, Field 01,
   Sapling 01 02 04; hornbeam Forest 01 02 05 08 10, Field 01 03, Sapling
   01 03 05.
4. Look at one: `./play.sh --lone-tree source/megascans/<species>/SM_<Pack>_Forest_01/SM_<Pack>_Forest_01.gltf X Z`.

What the export holds (verified on Black Alder and European Beech):

- **glTF materials are the mesh's slots in order, without the Impostor
  slot** (it only exists on the impostor LOD). Checked by UV ranges and
  heights: tiling UVs (v from -5 to 3) on the Tileable bark, 0..1 on the
  trunk base (0-1.5 m) and decoration, an atlas sub-range on TwoSided.
- **Mask** (linear, `TC_MASKS`): on leaf and decoration cards R opacity,
  G roughness (leaves ~0.61), B translucency (leaves ~0.42, twigs ~0); on
  bark (trunk, tiling) R roughness, G ambient occlusion, B height (G
  correlates with B +0.37..+0.42, R -0.20..-0.30 on the beech's Trunk_01
  and Tileable, 2026-12-03; staged before that date, bark read G as
  roughness). A unused. The Albedo's alpha is solid.
  `cook_ready.py` writes the base colour with R as alpha (cards), a
  metallicRoughness map with the roughness in G and metallic 0 (bark: a
  glTF ORM, the AO in R, also its occlusionTexture), and
  `diffuseTransmissionFactor` = 1.1 on leaves (mature beech leaves'
  transmittance over reflectance, decisions.md #32; the Mask's B is an
  artist weight and not used), decoration 0. That source factor means "the back transmits t times the
  base colour", not KHR's share: `meridian-cook --tree` translates it to
  KHR (`khrLeafTransmission`, tree.h: base colour scaled by 1 + t, reused
  as the transmission colour texture, factor t / (1 + t)).
- **Normal maps are already OpenGL (green up)**, as glTF wants, although
  Unreal itself is DirectX: measured by the curl of the map
  (corr(dNx/drow, dNy/dcol) = -0.16 to -0.30, the sign of the known-GL
  Bark012 map's -0.37; a DirectX map gives a positive value). Flipping
  green made bark look melted and lit from below.
- **Albedo adjustments**: Unreal applies a texture's `adjust_*` settings
  at build time and the PNG exporter writes the unadjusted source; the
  beech's leaf atlas has brightness 0.9 and hue 355, which
  `cook_ready.py` applies (in linear HSV, as Unreal does). The alder's
  are identity.
- `COLOR_0` is wind and blend data (leaves: R phase, G, A per-leaf; trunk
  base: A drives `MA_Foliage`'s dithered trunk-to-bark blend), not AO.
  `cook_ready.py` writes the Trunk slot MASK (cutoff 0.5), and the tree
  cook keeps COLOR_0 alpha only on a masked single-sided material whose
  base colour has no alpha (`isFadeMaterial`, tree.cpp): the trunk base
  is cut where base alpha x vertex alpha < 0.5 (a hard edge, no dither).
  Leaves, decoration and the tiling bark drop it (the alder Tileable
  carries alpha < 1 on 4-7% of its vertices: blend data, not a fade).
  The plant cook drops a Megascans plant's COLOR_0 too (wind data).
  `TEXCOORD_1` is constant per
  primitive (dropped too).
- MI parameters (`inventory.json`) not reproduced: Albedo Tint with
  "Tint BaseColor" (identity with "Split Albedo Controls", whose leaf and
  branch tints are white), "LightInfluence BaseColor Strength" 3,
  specular 0.2-0.3 (Unreal F0 0.016-0.024 against our fixed 0.04),
  seasons and per-instance colour variation, wind. The master's graph was
  not readable from Python (`get_material_property_input_node` returns
  nothing for its attributes).
