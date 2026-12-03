# Resume here (entry point; section 00 added 2026-12-03 15:50 at the close of the night and day shifts; sections 0-10 date from 2026-12-02)

Read this file first, top to bottom, before forming any opinion about what
to do. It holds current truth only. History lives in git
(`git log -- docs/superpowers/resume.md`) and in `docs/decisions.md`; known
issues in `docs/backlog.md`. Update this file before a session ends.

## 00. Night and day of 2026-12-03 (01:30-09:15, 14:35-15:50): read this first

Where this section and anything below differ, this section is newer. The
full log, with every measurement and every wrong turn, is in the main
checkout (git-ignored): `.superpowers/fable-review/director-night-2026-12-03.md`.
Lane reports: `.superpowers/fable-review/reports/2026-12-03-{night,day}-<lane>.md`
(each day report opens with a "Closing" section and the exact next step).
Briefs: `.superpowers/fable-review/prompts/2026-12-03-{night,day}-*.md`.
The machine was switched off at about 09:15 with lanes running; nothing
was lost from git.

**The configuration the user plays** (from the main checkout; `--look
clearings` itself is unchanged, the night's work rides as flags after it):

    flock /tmp/meridian-gpu.lock ./build-release/game/game --terrain assets/terrain/relief-0.5.height --trees --visibility on --look clearings --shadow-scroll on --gi-fresh-budget 1024 --camera -801.5 1079.7 -107.5 2.356 0.02 --sun 0.198 0.643 -0.740 --voxel-self-shadow 0 --voxel-shadow-offset on --cascade-ladder on --grass-trunk on --grass-banks on --foliage-specular-aa neighbours --forest-patches on --tree-palette energy2c --weather scattered --effects cloud-shadow=0.6,cloud-footprint=1,shade-light=1,cloud-cells=2,cloud-cirrus=1,cloud-cirrus-veil=1,far-matte=1,ground-canopy=1

Verified from main after the reboot: 0 validation errors, about 11.4 ms at
that pose, resident 6920 MiB. A view line's `--effects` replaces the whole
set. `cloud-flat-base=1` is NOT in it (see clouds below). The palette
`energy2c` lives in `assets/` (git-ignored) with warm cluster caches; its
recipe is `tools/unreal/leaf-palette-energy2c.json`.

**On main, each behind its flag, default unchanged:**
- `--cascade-ladder on`: eight sun cascades (ratio 2 to 1280 m, then 5120 m);
  tree shadows keep their dapple to about 100 m. Not at 200 m (backlog row).
- `--voxel-self-shadow 0 --voxel-shadow-offset on`: the forest from the air
  was dark from over-shadowing, not albedo (forest / meadow 0.18 -> 0.29,
  his 1.jpg 0.43).
- `--tree-palette energy2c`: the pick after four rejected variants. Bark
  channel layout fixed (the cook read AO as roughness), trunk maps at 4096
  (trunk-base texel density was 0.4-0.8 per mm at 2048: the blurry trunk),
  Megascans roughness Min/Max baked. Textures are shared by content across
  models (resident 7924 -> 6644 MiB).
- `--grass-trunk on --grass-banks on`: no soil under lone trees, green banks.
- `--forest-patches on`: patch proxies past 3.66 km; high aerial 36.8 ->
  14.0 ms. No findable boundary in stills or a fly; with patches the far
  field has 10-15 % more contrast than with trees (coverage: patches cover
  about 10 points less ground; which side is right was being tested with
  the path tracer when the machine went down).
- `--effects ground-canopy=1`: GI probes' uncached ground hits took open sky;
  the forest floor's sky was 3.4x the path tracer's, now 1.18x; the floor's
  total light equals the tracer's (1.005x).
- `--weather scattered`, `cloud-cells=2`, `cloud-cirrus-veil=1`,
  `cloud-flat-base` (see below), `far-matte=1`, `--sky-reflection horizon`,
  `--foliage-specular-aa neighbours` (same-leaf rule).
- `--grass blades`: the FIRST ground-cover generator (blades to 192 m fading
  into a shader grain). The user rejected it; see below. Off by default.
- Tools: `meridian-cook --clusters` (cluster cache off the GPU),
  `--capture-views` views named `*.pfm`, per-view camera motion in
  `--capture-views`, `tools/routes/parity-relief.route` on a lane branch.
- Exposure snaps to its target after a cut. Before this, every capture of
  30-45 frames was 1-1.6 EV darker than the game: every absolute brightness
  judgement made on captures before main 0517b605 is void (A/B ratios hold).

**What the user said, in order (2026-12-03):**
- "everything needs to be photorealistic"; no frame may show where grass
  (or any representation) ends.
- Afternoon topics: grass, sun light through the canopy, close lighting
  under the trees ("inside the forests it doesn't look natural at all"),
  small shadows (contact, micro).
- On the grass, three times: the fade is "clearly noticeable when they
  start, diminish and end"; "would need to span at least 3x the range
  before starting to reduce"; "even at 3x the range it's still very very
  noticeable".
- A screenshot of the clouds toward the sun with contour lines
  (`.superpowers/fable-review/reports/user-2026-12-03/clouds-toward-sun.png`).

**In flight when the user shut down (15:50), each on a pushed branch; read
the lane's Closing before touching it:**

| Lane (worktree) | Branch | State |
|---|---|---|
| ground (`meridian-ground`) | `day-ground-table` | Third approach, just begun: a blade-field response table baked from the real blade shader, the ground past the blades shaded from it, so the far field is the prefiltered near field by construction. Proof by numbers first. Est. 3-4 h. `day-ground-agg` (d034920b): 3-D-distance quadtree, aggregation, `grass-range=N`; fixed from the air (no disc), two materials at eye height. `meridian-ground/build-release` is the user's pinned build of it |
| canopy (`meridian-shade`) | `day-canopy` and its exposure branch | `exposure-shade=N` (coverage-weighted highlight rule + shade cap raised by N EV) being built. Settled forest interior: EV 9.80, display mean 46/255; the plain meter wants 7.41 (mean 100); the highlight rule and the 3 EV shade cap both bind. `canopy-sun` (+2-3 % for 0.5 ms) and `leaf-through` (no effect: leaf transmittance too low) are parked, not shipped |
| near (`meridian-seam`) | `day-near` | `--gi hybrid` near field: clear win on grass, almost nothing in the forest (radius capped at 180 px). `near-reach=3` was worse (stole the fine samples). A 12-step cubic variant was next; if it finds little, the interior's flatness is exposure and content (bare floor), not occlusion |
| shadows (`meridian-clouds`) | `day-shadows` | `contact-screen=1`: fixed-pattern screen-space march, 0.09-0.12 ms, blades cast and receive through depth. Stability pairs not yet run |
| sky (`meridian-palette`) | `day-sky` | The contour lines are the view march's sun march never leaving the layer at `cloud-cells=2` (it tests against the global top) and falling back to the 29 m shadow map. Fix built: `cloud-sun-march=1`, `cloud-forward-diffuse=1`. Until merged keep `cloud-flat-base` out of the configuration |
| perf (`meridian-far`) | `day-perf` | `--effects voxel-brick-hiz=1`: per-brick Hi-Z with a phase-1 retest, image-equal in stills and motion, -1 to -2.5 ms in forest views, nothing at the start view. Route pair and build-check owed. Relief route on the morning configuration: 14.77 ms average, 1 % low 44.7 fps, voxel passes 5.3-7.4 ms per ground segment |

**Open, in the user's words or measured:**
- Grass: the whole meadow must read as covered; see the ground lane.
- Forest interior near black: exposure bounds (above), leaf energy (a
  palette with twice the leaf energy is 1.1 EV brighter inside but equals
  the meadow from outside), an empty forest floor.
- Leaves: a milky grey-blue haze on sunlit leaves up close (no
  `--sky-reflection` mode removes it); backlit leaves are dark slabs.
- Clouds: tops read smooth (quarter-resolution march; half-res costs 15 %
  more flicker and was rejected); cover 24 % against his 29-37 %.
- No forest beyond the terrain crop.

**What the director got wrong (so the next one does not):**
- Judged the grass on stills and band means, twice. The user judges in
  motion, walking and flying; a matched mean hides a difference in
  structure. Ask "would the user find the line while playing".
- Steered the dark forest to albedo; a lane's split showed the sun term.
  Guessed cloud shadow, meadow albedo and a cloud ramp as causes; each was
  wrong. Have a lane split the cause before steering.
- Trusted capture brightness for hours while captures were 1-1.6 EV dark.
- Lanes sat dead or idle for one to two hours twice (scout, audit) and one
  polled 22 minutes for the GPU: check lanes on the clock, and lanes queue
  on the flock, never poll.
- Sent a command to the user while its build directory was being rebuilt.
  The user's build directory is pinned; lanes build elsewhere.
- Usage: eight Opus lanes plus a Fable director burn a 5-hour window in
  under three hours; the week went from 50 % to 71 %.

## 0. Evening shift 2026-12-02 (18:45-20:15)

Eight lanes for ninety minutes. Where this section and sections 2-5 or 8
differ, this section is the newer truth. Lane reports, each with a closing
section and the exact next command:
`.superpowers/fable-review/reports/2026-12-02-evening-<lane>.md` (main
checkout, git-ignored): shade, seam, ground, far, palette, clouds, and six
Unreal readings `...-scout-unreal-<topic>.md`. Briefs and the common rules:
`.superpowers/fable-review/prompts/2026-12-02-evening-*.md`.

**What the user said (18:44).** The grass and the rocks are placeholders:
off until the engine is good; new assets come later. Trees pop when flying
toward them ("our voxel work is worse than his"). Build over measuring: no
lane may wait on the GPU for long (5-10 minutes at most), and hours of
measurement to find a dead end are not acceptable.

**On main now (`git log`), all reviewed, defaults unchanged unless said:**
- Rocks and ground cover off by default (`--rocks on`, `--ground-cover on`
  bring them back); the sward covers the meadow from 0 m through a
  density-only grass layer; olive meadow tint; clumps fade at grazing
  views. Start view 12.50 -> 11.5-11.9 ms, resident 8994 -> 7876 MiB.
- `--shade-light on`: the sward's sky no longer loses the blades' mean
  transmission twice; the voxel crown fill without the self-shadow.
- `--voxel-leaf-ambient crown`: leaf voxels take the triangles' crown term
  near the camera; the brightness step at the voxel-to-triangle switch is
  gone (crown box mean step +1.2 -> 0 in the fly-in). `--voxel-fine M` and
  `--cascade-blend F` exist; neither removed a pop (voxel size is not the
  pop; a wider blend was inconclusive).
- `--foliage-roughness-floor R` and `--sky-reflection filtered`: A/B only.
  The floor at 0.45 removes the sky flecks seen from above but only a
  quarter of the flecks at the switch.
- `--effects cloud-footprint=1` (the march's jitter over the whole 4-pixel
  texel: the stair-stepped edges were that), `cloud-base-light=X`,
  `cloud-cirrus=X`.
- `--look clearings` now also sets `--shade-light on`, `--voxel-leaf-ambient
  crown` and `cloud-footprint=1`.
- The Debug abort of the preset ("GPU far field differs from the CPU
  replica") is closed: it was the check (one voxel at the smallest
  extinction code), not the forest.
- `tools/gpu-run.sh LANE SECONDS -- command`: the GPU lock with a wall-time
  budget and a log (`.superpowers/gpu-log.tsv`). `build-check` (CLAUDE.md
  Commands): validation and every CPU-replica check at Release speed; use
  it instead of Debug runs for validation.
- The game's `N` panel for DLSS5VKLayer's neural rendering (a look
  reference, not a path; decisions.md "Neural rendering as a look
  reference").

**Measured tonight, the causes (do not re-derive):**
- Black tree shadows on the meadow, three causes. (1) Soil: around every
  tree forestDensity > 0 turns the ground to the dark forest-floor role and
  removes the grass layer and the sward, so a lone tree's shadow falls on
  brown soil (base colour 0.054 0.057 0.020). (2) The aerial perspective
  adds blue in-scatter over the shade (with it off the shade's R/B goes
  0.64 -> 1.43). (3) The grade's contrast 1.4 pushes the shade down.
  Shadow-on-sward over sunlit sward, display green: ours 0.110, his
  `twitter-2026-11-25/3.jpg` 0.18-0.21 with R about B. Contrast 1.2 plus
  `aerial-distance=0.5` gives 0.177 and R/B 0.90 (the lane's pick, NOT in
  the preset: a whole-frame grade change the user must see; the grade is
  `tools/grades/clearings-shade-c12-2026-12-02.json`).
- Tree pop on approach, ranked: the switch at about 33 m (leaf ambient,
  fixed; then the SUN's specular flecks on triangle leaves, open), the
  shadow going from blob to dapple across the cascades (four cascades
  stepping 4x in texel size; open), dark blob crowns far away.
- Leaf flecks: the beech leaf atlas has perceptual roughness median 0.21
  taken raw (the source material remaps it). Plastic trunks: bark albedo Y
  0.058 against the sky's reflection at the rims, not low roughness. Olive
  bark: not the texture and not reproduced in the ambient at one pose.
- Unreal hides its triangle-to-voxel switch by size alone (voxels at about
  1 pixel), has no forest patch proxy, and gets penumbra from the sun's
  angle with 17 shadow clipmap levels at 2x steps.

**Parked on branches (pushed), with a verdict each:**

| Branch (worktree) | What | State | Next |
|---|---|---|---|
| `forest-patches` (`meridian-far`) 472a83b | Forest patch proxies stage 1, `--forest-patches on` | Look holds (0.68/255 at the aerial), cost FAILS: 49.89 ms against 36.59; traversal and cluster cull did vanish, but 101.7M patch voxels (1830 per cell, spec assumed 270) draw as full quads; bake 34 s, +2.2 GiB. Based on 78173f9 | Thin the patch at the bake (visible shell per column, coverage threshold), count voxels on the CPU first, then one launch |
| `seam-2` (`meridian-seam`) ee62321 | Ratio-2 cascade ladder, `--cascade-ladder on` (9 cascades at 2048^2, SceneData 2848 -> 3040) | Built, one fly-in: +64 MiB, 6.86 -> 7.00 ms, shadow detail about 25 m earlier in smaller steps. Unreviewed, no validation run, not measured with placement or `--shadow-scroll` | Review, `build-check` run, a fly-in with trees and scroll |
| `shared-palette` (`meridian-palette`) 642fe01 | Palette cook for bark and twigs with the leaf roughness floor baked in (`light1-bark1`, `chlorophyll1-bark1`; cooked, on disk under assets/) | Unreviewed, look not captured | `run56.sh` in its scratch (two launches), the trunk / twigs / crown sheet, review |
| `clouds-wip` (`meridian-clouds`) 6f9180d | Half-resolution cloud reconstruction (Unreal's way) + shapes v1 patch | Builds, never run | A 10-frame turn sequence; then the sky capture must follow `cloud-base-light` (it fails under overcast without that) |
| `shade-wip` (`meridian-shade`) 0820e7f | Leaf transmission through the crown (two varyings + one cascade lookup) | No visible effect at the pose tried; needs a backlit lone tree | After the shadow ratio is settled |

**Where to resume, in order:**
1. The user plays the command in section 2 (unchanged; the preset carries
   tonight's fixes) and the shade A/B: the same command plus
   `--grade tools/grades/clearings-shade-c12-2026-12-02.json --effects
   cloud-shadow=0.6,cloud-footprint=1,shade-light=1,aerial-distance=0.5`
   (`--effects` replaces the preset's whole set, hence the full list).
2. Grass to the trunk under lone and skirt trees (the soil cause above;
   the rule to try first is in the ground lane's report, "Next").
3. Sun-specular flecks on triangle leaves at the switch (palette lane's
   report, "Next": the visibility path's quad partner on the same triangle
   leaves the foliage specular AA nothing to filter; premise test named).
4. The cascade ladder: review and land.
5. Patch proxies: thin the bake, re-measure.
6. Clouds: reconstruction for the edges; shapes.

**What the director got wrong tonight:** the first four launches were
sized past their budget and died at the cap (startup with trees takes
70-90 s while eight lanes compile, and it holds the lock): builds run under
`nice -n 19` from the first minute next time, and every launch states its
estimate. Three lanes took the same SceneData pad: hand out bytes in the
briefs. The patch proxies went to the GPU before anyone counted their
voxels on the CPU. 59 launches, longest wait 281 s, 15 not exit 0.

## 1. The reference: look at it before anything else

The target is the Chlorophyll Engine (indie, author "Toni Macaroni"). The
user judges every frame against it, as a whole frame. Do these three
things before proposing work:

1. **Look at his frames.** `assets/reference/chlorophyll/` (`README.md`
   lists them): four video frames (`*.png`) and seven from his Twitter,
   `twitter-2026-11-25/1.jpg` .. `7.jpg` (`1`, `2`, `4` are 2560x1440 with
   his overlay: gpu 12.6-12.9 ms). `assets/` is git-ignored; in a worktree
   it is a symlink to the main checkout's.
2. **Read his FAQ, verbatim:**
   `assets/reference/chlorophyll/faq-2026-11-26/faq.md`, then `notes.md`
   beside it (an earlier director's reading; a reading, not fact).
3. **Read his other statements:**
   `docs/superpowers/research/2026-11-21-chlorophyll-youtube-replies.md`
   and `2026-11-21-chlorophyll-x-replies.md`.

What he states, and where we stand on each (2026-12-02):

| His statement | Ours |
|---|---|
| Meshlets / cluster LOD, small triangles drawn as voxels, no impostors | Same. Cluster DAG with voxels inside it |
| Visibility buffer | On main behind `--visibility on` (stages 0-3). Not the default until the user says so |
| GPU culling coarse to fine; coarsest voxel levels stored with the tree so the walk is skipped | Culling same. The shortcut was built and measured: -1.0 ms at one extreme view. Closed |
| Far forest: HLOD voxel proxies for whole patches, trees no longer processed one by one | Not built. Premise measured (ceiling 25.4 ms at the high aerial view; a stand-in keeps most of it but shows flat mats and a seam). 12-14 lane days; the user decides. Spec draft: `docs/superpowers/specs/2026-12-02-forest-patch-proxies-design.md` |
| No hardware ray tracing; "rather high resolution VSM" plus screen-space shadows | Cached cascades; `--shadow-scroll` keeps texels across motion (cascades 0-3, behind the flag). Screen-space contact shadows exist, small |
| GI: screen-space near field (visibility bitmask, SSILVB) + world-space voxel cone far field | Far half: SH L1 probes (default). Near half: `--gi hybrid`, on main behind the flag since 2026-12-02, motion not gated (see section 4) |
| All asset textures to mid-grey, recoloured from one shared palette | Leaves only (`light1`). Bark, ground, rocks keep their own colour. Beech bark reads olive; the leaf palette is the suspect (cause not checked) |
| AgX with added contrast and input colour ratio preservation | AgX, contrast 1.4, highlight chroma (on in the clearings grade) |
| Rule-based scattering in Houdini: size gradient on the skirt, full canopy outside, sparse bottom | Causal placement layers; `--forest-rule clearings` |
| Clouds 2.5D, art-directed | Volumetric, kept by the user's choice |
| Own scans, no Quixel assets | Megascans trees (3 species, 30 variants, 4 of them dense-crowned) |

## 2. Run what the user ran

From the main checkout, Release build (`cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release && cmake --build build-release`):

    flock /tmp/meridian-gpu.lock ./build-release/game/game --terrain assets/terrain/relief-0.5.height --trees --visibility on --look clearings --shadow-scroll on --gi-fresh-budget 1024 --camera -801.5 1079.7 -107.5 2.356 0.02 --sun 0.198 0.643 -0.740

Rebuild `build-release` first: it may be older than main. About 12.6 ms at
that start pose (the user's start frame, `w4` in `views-relief2.txt`; not
CLAUDE.md's Napf "Start view"), 78-130 fps on the ground in the user's
session (2560x1440 DLAA). `--look clearings` is one flag for the whole
candidate look (cli.md lists what it sets). Without `--look clearings` you
get main's default look, which is what every older document describes.
Pages with the night's frames, in the main checkout, git-ignored:
`.superpowers/fable-review/reports/look/morning-page.jpg` + `.md`,
`relief-sheet.jpg`, and the lanes' reports `reports/2026-12-02-*.md`.

## 3. What the user said after playing (2026-12-02, about 13:40)

The user played the command above and sent seven screenshots
(`.superpowers/fable-review/reports/user-2026-12-02/1.png` .. `7.png`).
The director named the issues and the user answered "you got basically all
the points right". Largest first:

1. **Shade goes to black.** Inside the canopy the frame is near black
   (5.png); shadowed leaves and leaf undersides are black silhouettes with
   no light through them (2, 3).
2. **Bark up close:** blurry stretched texture, wet plastic specular,
   faceted trunks and branch joints, beech bark tinted olive (1, 3).
3. **Leaves up close:** flat identical cutouts, waxy blue-grey sheen, pale
   flat twigs, leaves not attached, blue-grey leaves against lime grass
   (2, 4).
4. **Clouds:** blocky, stair-stepped, posterised (7).
5. **Mid and far:** smeared far meadow and soil, soft blob crowns, grain
   at the voxel switch, a lone tree with white branches and sparkle (4, 6, 7).
6. Not the renderer: the banding in screenshots 2, 3, 4, 6 and 7. Those
   files are 256-colour PNGs (`file` says "8-bit colormap"); 1 and 5 are
   RGBA and shows none. Almost certainly the capture tool; confirm
   with one truecolour capture of the same view and ask the user for
   full-colour captures next time.

The user then noted, correctly, that proper ambient occlusion (GTAO or the
bitmask), more GI work, contact shadows and micro shadows are all still to
come. The director's caveat, which the user did not dispute: **those
passes only remove light; the black shade is missing light.** The path
tracer says our shade is already 6-40 % too dark and the forest floor
about 15 % (lane light, 2026-12-02). So shade energy comes first and
occlusion is tuned on top of it, not the other way round.

The night's work fixed the far and mid view (land, forest mass, sky). The
near view, where the player stands, was not touched. That is the gap now.

## 4. State of every feature (2026-12-02; hashes from git)

Nothing below is "closed" in the user's sense (played in motion and
accepted) except where it says so. Categories are literal.

**On main and the default**
- Cluster LOD + voxel trees, raster sun cascades, GI probes, DLAA,
  volumetric clouds, causal placement, haze `clear` + grade G4, leaf
  palette `light1`. Described in CLAUDE.md and `docs/reference/`.
- Tonight, default behaviour unchanged but faster or more correct: far
  window of the terrain shadow-height map (9c71934), per-voxel brick
  listing (e2e585b), route teleport frames excluded by `bench-route.py`.

**On main behind a flag: built, reviewed, waiting for the user's default call**
- `--visibility on`: visibility buffer stages 0-3 (0e64cce), the resolve's
  specular AA (2c7b1f0), opaque lists and phase-0 voxel quads before the
  terrain (d0b13a3). Parity route with trees, `route all`: at midnight 33.7 fps off
  and 45.6 on; now about 38 off (one run, before the last merges) and
  about 52 on (about 56 with teleport frames out). Owed before default
  on: `tools/motion-gates.sh` and the rest of `motion-clarity.sh` on vs off.
- `--look clearings` (0379695 .. 17ae529): `--forest-rule clearings`
  (meadows on gentle ground and wet floors, slope read over 24 m), the
  clearings grade (blues back, highlight chroma), `--haze clean`,
  `--effects cloud-shadow=0.6`, far meadow tint from 400 m out, meadow
  mottle (tint centred on 1 since 65d69b4), orange-yellow flower drifts, `--voxel-crown-light on`,
  `--forest-picks domes`. The user played this.
- `--shadow-scroll on` (6e4ffb2, then cascades 2-3 with the last merge):
  cascades 0-3 keep their texels and render only the entering strip;
  instances with a draw distance cast by size (half a texel of the
  cascade). Sprint p99 7.85 -> 1.10 ms; fly 30 m/s frames over 1 ms
  249 -> 69. Owed: a Debug run on the final constant and together with
  `--gi hybrid` (both use the last 8 bytes of SceneData; the merge placed
  them side by side), sprint and parity numbers under the size rule.
- `--effects aerial-distance=S` (default 1): less air on surfaces, sky
  unchanged. At 0.5 the far forest reads darker; not in the preset (it
  explains two thirds of the far crowns' lift at the Napf aerial, and no
  value puts the lit crowns under the meadow there).
- `--gi-fresh-budget N` (4a11f2d): a per-frame budget for fresh GI probes.
- `--gi hybrid` (merged 2026-12-02, branch `ssilvb`): the screen-space
  near field (contact occlusion + near bounce), 0.2-0.6 ms. Until commit
  1b1ed68 its trace never ran (a sign error): every statement about its
  look or cost made before that is void. With the trace running it shows
  at a meadow tree line, is near identical at the user's start frame, and
  is no further from the path tracer than probes except on grass, which
  the tracer cannot judge. NOT gated in motion (the runs were cancelled
  when the user took the GPU): `tools/motion-gates.sh` and the forest rows
  of `motion-clarity.sh`, hybrid against probes, are owed before it goes
  into any preset. It only removes light plus a small bounce: see section 3.
- A/B flags from the night, default neutral: `--grass-tint`, `--sward-tint`,
  `--forest-footprint`, `--voxel-self-shadow`.

**Known defect found 2026-12-02 about 14:00: closed the same evening**
- The checked run of the preset aborted with "GPU far field differs from
  the CPU replica". It was the check, not the forest: one voxel in 30848, at
  the extinction code's floor (decisions.md "Far field check: extinction
  floor"). The forest on screen was right all along.

**Work in progress, not on main**
- Nothing in code.

**Measured, deliberately not built**
- Forest patch proxies (his HLOD): measured, spec draft in
  `docs/superpowers/specs/`, waiting for the user's build / no-build call
  (table in section 1).
- Terrain through the visibility buffer: ceiling about 0.2 ms after the
  draw-order change.
- Tall grass past 120 m: blocked by the 24-bit instance id space.

**Barely started or not started**
- Shade energy under and inside canopy; leaf back-face transmission as the
  user sees it (section 5: this is where to resume).
- Bark: roughness, texel density / detail layer, geometry facets, olive
  tint (palette suspected). Leaves up close: shape variety, sheen, twigs.
- Cloud upsample quality.
- Ambient occlusion on the resolve beyond the near field; contact and
  micro shadows re-tuned on the final GI image.
- Voxel passes on ground views (bricks + voxel trees, 4-5 ms per ground
  segment): premise started, one control run only.
- Wind, frame pacing and present timing, HDR output, water, sound, forest
  floor assets, forest beyond the terrain crop.

**Tried tonight and closed, with figures in decisions.md / backlog.md**
- The FAQ's terminal-cluster shortcut; a software raster for small
  triangles; coarser GI probe march (darkens under canopy); crown fill off
  as a default (greys the forest); matching the voxels' lobe mix to the
  triangles' (greys the forest); denser forest to darken it (+11 ms, no
  change); a wider skirt band; grade contrast beyond 1.4 (crushes blacks);
  warm grass tints at eye height.

## 5. Where to resume, why, and how

**Before anything, ask the user once** which near-view item bothers them
most (backlog section "Near view (user play session 2026-12-02)" has one
row per item with the evidence and what earlier rows measured). Unless
they name another, the first work is:

**Shade energy.** Why: it is the user's largest finding, it is the
frame the player stands in, and every later lighting pass (AO, contact
shadows, micro shadows, the near field's occlusion half) removes light, so
tuning them on a shade that is already too dark bakes the error in.

How, in order:
1. Reproduce the user's frames: the command in section 2, walk into the
   forest from the start pose; find capture poses matching 5.png (inside
   the canopy), 2.png and 3.png (leaves against sky and in shade). Save
   them as lines of a `--capture-views` file (`name --camera X Y Z YAW
   PITCH --sun X Y Z`, as in `tools-2026-12-02/views-relief2.txt`), all run
   with `--terrain assets/terrain/relief-0.5.height --trees --visibility
   on --look clearings`.
2. Measure before touching anything, raster against `--reference` at the
   same pixels and the same `--frames` warm-up, both `EV` lines quoted
   (lane light's method and scripts, copied to the main checkout:
   `.superpowers/fable-review/tools-2026-12-02/shade-split.py`, with the
   night's view lists `views-relief2.txt` and `views-page.txt`; and the
   `--debug-view` splits: sun, ambient, specular, base-color; method and
   commands in `.superpowers/fable-review/reports/2026-12-02-light.md`:
   `--effects pom=0 --bloom 0 0 [--reference 64]`, then
   `tools/reference-compare.py ... --ev`; `shade-split.py` has crop rows
   hard-coded for the views w4, e4 and r3 only; `views-relief2.txt` is for
   the relief patch, `views-page.txt` for the default Napf terrain).
   Separate four
   things, one control each: ambient arriving under and inside canopy
   (probes: spacing, leak-proofing, the canopy visibility terms);
   transmission through leaves on back faces and in shade; bounce from
   sunlit neighbours; auto exposure when the view is all shade.
3. Fix the largest, behind a flag, judged at a pinned EV at those poses
   (both `EV` lines quoted: an all-shade frame lets auto exposure undo the
   change, section 6), then on whole frames with meadow in view (the
   user's start frame), then by the user in motion.
4. Only then: land the near field on that base, then contact and micro
   shadows.

In parallel, no dependency on lighting: bark (roughness and the palette
leak are quick; texel density and facets are not), leaf sheen and twigs,
cloud upsample. One lane each at most.



## 6. Tested and false: do not re-derive these

Each was believed, then measured. Entries in decisions.md / backlog.md and
the lanes' reports of 2026-12-02 hold the figures.

- "The 1 % lows of the route are stutter." Four of five segments' lows
  were the route's own teleport frames. Real motion spikes are cascade
  re-renders.
- "`aa` costs 1.36 ms." That was a 1920x1080 capture. DLAA is 2.4 ms at
  2560x1440 and scales with pixels.
- "The near field is correct but nearly invisible." It was not running.
- "Voxels should match our triangles." Our triangles are a biased
  yardstick (the cascades leak sun into distant crowns); the whole frame
  against his frames is the judge. Matching further greys the forest.
- "Far crowns are pale because of the crown fill." Removing it greys the
  forest. The fill gated by the crown's own shade, on a scene whose
  exposure the meadows pin, is what darkened it.
- "A wall-to-wall forest frame can show whether the forest got darker."
  Auto exposure takes 0.15-0.6 EV back. Judge on a frame with meadow.
- "The blue-grey veil over shade can be removed by shadowing the
  in-scatter." Measured 2026-11-28: 3-5 display values. It is sunlit air
  in front of the slope; the answer was less air (`clean`).
- "More grade contrast gives his dark forest." Contrast 1.4 is already in;
  more crushes blacks; his blacks are lifted. What is left is an ordering
  (his meadow is brighter than his lit crowns; ours reverses with
  distance), which no tone curve changes.
- "Our lighting model makes shade the wrong colour." Against the path
  tracer the hue is right and the level 6-40 % too dark.
- "The dome look needs new assets." Four of our thirty variants are dense;
  `--forest-picks domes` brings the fine-to-crown grain ratio into his
  range. New dense-crowned species would still add variety.
- "A hard forest edge is missing skirt trees / forest-floor material."
  It was steep cut banks left bare by the grass layers.
- "Ambient occlusion will fix the dark near view." See section 3.
- "A single cold capture pair proves a change is exact." Two build
  directories of one source, or the first view of a launch, differ by
  about 0.12/255. Use one binary pair, `--placement off`, a warm-up view
  first; then expect 0.0000.

## 7. Gates and the number

- Parity route (`--benchmark 60 OUT.csv --route tools/routes/parity.route
  --trees [--visibility on]`, `python3 -I tools/bench-route.py`),
  2560x1440 DLAA, GI on. Rows: `route` (teleport frames out, what the gate
  means) and `route all` (the figure quoted to the user before
  2026-12-02). Midnight 2026-12-01: 33.7 fps off, 45.6 on (`route all`).
  Now on main: about 38 off, about 52 on (`route all`), about 56-57 on
  (`route`). Target: average <= 8.3 ms, heaviest segment <= 11.1 ms, 1 %
  low >= 60 fps per segment. Proof of technique, not a merge gate.
- VRAM: resident <= 12 GiB, transient peak <= 14 GiB at the showcase
  views; every spec states its delta.
- "Done" is the user's eye in motion on the 4 x 4 km relief patch, flying
  included. A goal is closed only when the user has played it and said yes.

## 8. Branches and worktrees at close (verdict for each)

As of the end of the session of 2026-12-02; verify with
`git worktree list` and `git branch -vv`.

Everything of the session is on `main` (pushed). No code is parked on a
branch. Deleting a branch or a worktree needs the user's word.

| Worktree (beside the repo) | Branch | State | Verdict |
|---|---|---|---|
| `meridian` (main checkout) | `main` | switched from the stale `g1` on 2026-12-02; Release build in `build-release` | work here |
| `meridian-main` | detached | the merge worktree of the night | remove (nothing in it that main lacks) |
| `meridian-light` | `ssilvb` (merged) | | remove with its branch |
| `meridian-look` | `look-night` (merged) | | remove with its branch |
| `meridian-ceiling` | `tmp-tree-max-distance` | throwaway of the patch-proxy premise; its uncommitted stand-in is in its tree and saved as `.superpowers/fable-review/tools-2026-12-02/standin.patch` in the main checkout; tagged `archive/tmp-tree-max-distance` | keep until the user rules on patch proxies |
| `meridian-vpremise` | `bricks-voxel-premise` | throwaway, the voxel-pass premise that was started (`.superpowers/night/bricks/vp/run.sh` in it resumes it); tagged `archive/bricks-voxel-premise` | keep until that lever is taken or dropped |

Removed on the user's "delete approved" (2026-12-02): the worktrees
`meridian-vb`, `-motion`, `-lows`, `-fixed`, `-forest-spec`, `-scatter`,
`-vbreview` and the branches `g1`, `visibility-buffer`, `vb-tri`,
`voxel-look`, `docs-ref`, `motion-perf`, `lows`, `fixed-budget`,
`docs-closeout`, `forest-patch-spec` (all merged) and `fixed-costs`,
`motion-perf-pack`, `voxel-scatter-test` (unmerged, kept as `archive/*`
tags on origin). Each lane's scratch (logs, captures, the sheets its
report cites) moved to the main checkout,
`.superpowers/archive/<worktree>-2026-12-02/`: a report that names a path
under a removed worktree means that directory.

Not in git, in the main checkout under `.superpowers/fable-review/`
(survives reboots, unlike `/tmp`): `handover.md` (the director's own
notes), `prompts/2026-12-01-night-*.md` (the lane briefs),
`reports/2026-12-02-<lane>.md` (each lane's full record, with a closing
section), `reviewers/2026-12-02-*.md` (every independent review),
`reports/look/` (the comparison sheets), `reports/user-2026-12-02/` (the
user's screenshots).

## 9. How work runs (the user's standing rules)

- The director session steers lane windows by cross-session messages;
  lanes are Opus, never Fable; briefs in
  `.superpowers/fable-review/prompts/` (main checkout, git-ignored), each
  starting from a common rules file. Reports: a file plus five lines.
- One GPU. Six lanes spent up to two thirds of the night queued on the
  lock; four is the ceiling, two of them GPU-heavy. Lock per launch,
  views folded into `--capture-views`.
- Nothing merges without an independent review that reads the diff, not
  the lane's report. On 2026-12-02 every such review but one found a real
  defect. Reviews with a small simulator were the strongest.
- After a merge, run what the user will run, from the checkout they use.
- Before proposing a lever, grep `docs/decisions.md` and `docs/backlog.md`
  for it. Two levers proposed on 2026-12-02 had been measured on
  2026-11-28.
- Look changes land behind a flag with the old look kept; the user judges
  whole frames in motion, not ratios. Stability over sharpness.
- Still the user's alone: purchases and asset sources, default flips after
  playing, deleting branches or worktrees, structural builds of weeks.
- Commits: one change each, no AI attribution trailer. Every game run
  through `flock /tmp/meridian-gpu.lock`. Never kill by name pattern.
- Ceremony: structural changes get a spec and a plan; everything else a
  backlog row, the change and a decisions.md entry.

## 10. Unreal and assets

UE 5.9.0 preview-2 at `~/Apps/UnrealEngine` (read how it solves a lever
before building; never copy code); project `~/Documents/Unreal
Projects/MyProject`; import steps in `docs/assets.md`. A survey of free
assets that would add species and ground cover is at
`.superpowers/fable-review/reports/2026-12-02-assets-survey.md` (needs the
user's Fab account; dense-crowned species first).
