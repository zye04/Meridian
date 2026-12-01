# Resume here (entry point; updated 2026-11-28 evening)

Read this file first, ask the open questions below, and update the file
before ending the session. It holds current truth only: open questions,
branches, the order of work, the gates, and the state of main. Session
history lives in git (`git log -- docs/superpowers/resume.md`) and in
`docs/decisions.md`. Known issues: `docs/backlog.md`.

## Open questions for the user

Two, each answered in chat (the user opens no documents); the agent writes
the answer into the spec or here. Images are in the main checkout under
`.superpowers/fable-review/img/` (git-ignored).

1. Tree assets: the canopy from the air reads soft because the interior
   trees' crowns are small; a placement rule cannot give broad tops
   without low branches. Wanted: forest-grown variants with broad crowns
   and clean lower trunks (buy a pack, export from Unreal, or leave).
   Tools must be script-driven (SpeedTree was rejected because the agent
   could not drive its GUI). The one-tree premise test is still free.
2. `--forest-picks open` as the aerial-shot mode? Better from the air (s1
   28.26 -> 23.44 ms, separate round crowns), but closed and darker at eye
   height (22.57 -> 27.13 ms): a flag, not a default.

User's look calls of 2026-11-28: far ground uses the canopy shading by
default (Lambert = `--effects canopy=0`, for aerial shots); highlight
chroma stays off by default (at 0.6 the start view's white wall goes
cream; strength chosen later in a look pass).

Decided 2026-11-28: merge after a clean independent review; look changes
land on the director's judgment when they measure closer to the references
or the path tracer, the old behaviour behind a flag. Still the user's:
purchases, the tree source, destructive actions. Parked: DLSS 5 NR via
Optiscaler as a look reference (never shipping); the Unreal comparison.

## The lighting target

Our own `--reference` path tracer on our trees at the same camera is the
same-scene reference. The earlier "crowns 3x darker in the tracer" was an
exposure mismatch (raster 120 frames EV 12.59, tracer 30 frames EV 13.66);
at equal EV, linear, raster / tracer is 1.10 on the near canopy at o4.
Capture rule for any raster / tracer pair: same `--frames` warm-up on both
sides, quote both `EV` lines. Where it stands (each measured by capture;
six text-born causes were wrong):

- Crown light pair on main: voxel sun lookup at the voxel's centre and the
  crown fill (leaf voxels only, strength 2.0 is a fit above the
  single-scatter bound). o4 near canopy vs tracer: tops 0.77, shade 1.48
  (was 1.88), gaps 1.30, ring 1.79; the tops' ambient is short (0.38 with
  the fill off) for a reason not identified. The triangle tier leaks at
  ~330 m; cascade 3 at 4096 cures it but spikes in motion.
- Leaf-scale contrast at 2 px: ours 6.9, tracer 9.6, 1.jpg 10.1. The
  per-voxel sun pattern experiment closed (mean kept, 2 px 6.4 -> 6.7,
  frame-pair +13 %); it needs sub-voxel information.
- Interior sky light was 0.74 of the tracer's; GI canopy clumping (Omega
  0.71 from the prototypes' bakes) brought walk360 ambient to 1.02. Left:
  sunlit openings 0.82 (probe spacing), GI bounce excess (the foliage hit's
  sun, 1.84x), the leaf light's canopy term on top of the probes.
- Blue shade was the amount of haze in-scatter (the `clear` preset); the
  pale sky is AgX shoulder desaturation (highlight chroma, off by default).
- Far ground: the sward carries canopy light and clumps past the grass mat;
  eye-height hand-over within 0.03 of the blades. From above toward the sun
  it is 0.14 under the blades; structure at 200-500 m is not matched.
- Not levers: larger voxels, per-brick occlusion (12-18 % from the air),
  forest picks by edge, shadowed haze (backlog records each).

Default look on main (fc2874d): haze `clear` plus grade G4 (7000 K, EV
-0.8, offset 0.010, contrast 1.4, greens 0 deg x1.2, blues x0.6),
highlight chroma 0. Switches that restore earlier behaviour:
`--haze summer --grade tools/grades/starting-2026-11-28.json` (previous
look), `--tree-palette none`, `--leaf-light off`, `--effects
gi-clumping=1`, `--voxel-shadow-offset on` (the lookup's offset),
`--crown-fill off`, `--effects canopy=0` / `sward=0` (far ground).

User's criterion: forms read as solid at every distance ("structure, not
busy"); measure with `tools/band-contrast.sh` plus a squint pair. Ours
is soft at pixel size (o4 2 / 6 px 5.5 / 7.3 against 10.1 / 11.2) and
equal at crown size.

## Branches (2026-12-01; all pushed)

| Branch | Worktree | State |
|---|---|---|
| `main` (visibility buffer merged flag-off 2026-12-01, ff4d394; parity route with `--trees` 34.5 fps, 29.02 ms, one run) | `../meridian-main` | all look lanes of 2026-11-28 merged and closed: leaf light B, haze clear and the new default look, interior ambient (910e5a1), crown light pair (a107db9), far ground (7dc219e), highlight chroma off (fc2874d). The main checkout stays on `g1` (merged) until the director moves it to `main` |
| `visibility-buffer` | `../meridian-vb` | stages 1-2 plus the flag-off cost fix (58aead0), merged into main flag-off on 2026-12-01 (default `--visibility off`; second interleaved pair of 2026-12-01: frame main / branch 28.92 / 28.68 overview, 30.57 / 29.80 edge, 34.44 / 32.25 horizon; voxel trees edge 5.10 / 5.52, inside main's own span; `--placement off` picture 0.0000 at five views, 0.1184 at the first view, the order effect; VRAM equal, resident 11370 MiB). With `--visibility off` the picture is exact and the cost is main's (next: backlog Now row "Visibility buffer stage 3: voxel quads through the buffer"). Stage 3 (voxels) not started; with the flag on, voxel trees read 14.13 against 11.23 ms at the overview in one run, to settle before any flag-on measurement |
| `motion-perf` | `../meridian-motion` | WIP 963e063, do not merge: cluster packing made the route slower (29.63 -> 34.11 ms) |
| `voxel-scatter-test` | `../meridian-scatter` | throwaway premise test from ff4d394 (2026-12-01): compute raster of the voxel quads with a depth read before any work, against a depth-only hardware control; kill at 3.8 ms at aerial-low; report `.superpowers/fable-review/reports/2026-12-01-scatter-test.md` in the main checkout; never merges |
| `far-tier` | none | frozen as tag `archive/far-tier` (1deda3b), not merged: tiles cost more than trees; respecify (decisions.md "Far tile tier frozen"). Spec, plan and ledger copied to `archive/{specs,plans}/` |

Visibility buffer, close-out of 2026-11-28: the flag-off voxel-trees gap
(+0.8 to +1.0 ms at the overview and s1) was the cascade shadow taps moved
from `texture()` to `textureLod(, 0)` in every shader; dbd5026 (58aead0
after the rebase onto a15e03d) restores
implicit LOD in the forward shaders (overview 11.46 / 11.48 against main
11.20-11.54, picture 0.0000 with `--placement off`). The leaf-view scene
early gap did not reproduce. In independent review; the branch is rebased onto
a15e03d; merge flag-off after a clean review.

Every other unmerged branch was tagged `archive/<name>` at its tip on
2026-11-28 (merged branches are in main and have no tag), and the
`.superpowers/` notes of every worktree to be removed were copied to
`.superpowers/archive/meridian-<name>/` in the main checkout; the
branches and worktrees were removed on 2026-12-01 on the user's "delete approved" (18 worktrees, 51 local and 41 origin branches; 49 `archive/*` tags kept, local and origin; left: `main`, `visibility-buffer`, `motion-perf`, `g1` in the main checkout, `voxel-scatter-test`; floor
report, `.superpowers/fable-review/reports/2026-11-28-floor.md`). Recorded
experiments among them: `far-cell-occlusion` (parked), `shadowed-haze`,
`voxel-leaf-sun` (patch in
`.superpowers/archive/meridian-crownlight/.superpowers/crownlight/reuse/`),
`pt-targets` (tracer split switch), `forest-edge`, `tone-int`,
`clouds-25d`, `ground2`, `ground2-cliffs`.

Run-to-run floor with placement on: 0.2-0.6/255; only `--placement off`
is exact. Lane report shape: see CLAUDE.md.

## For the next session (not started; the user wants to brainstorm first)

- Leaf-scale sun on voxel crowns (2 px contrast 6.9 against the tracer's
  9.6 and 1.jpg's 10.1; needs sub-voxel information).
- Crown tops' ambient short for an unidentified reason (fill 2.0 is a fit).
- GI bounce excess (the foliage hit's sun; premise in the backlog).
- Far-cell occlusion; probe spacing (sunlit openings 0.82).
- Far sward from above (0.14 under the blades); far ground structure at
  200-500 m (terrain relief).
- Highlight chroma default (sky against warm whites).
- Final tone pass with `tools/tone-match.py`.
- Visibility buffer stage 3 and filtered coverage.
- Motion-gate thresholds under the new look.
- User questions: tree assets with broad forest-grown crowns;
  `--forest-picks open`.
- Later (unchanged): bark material lane; far wood triangle cost; AO
  respecified on the resolve; forest floor; far forest respec (horizon ring <= 1-1.5 ms, stage 0 first); wind on
  trees and grass; frame pacing, HDR output, final grade; water; sound.

Ceremony by size: structural changes (visibility buffer, far forest,
wind) get a spec and a plan; everything else gets a backlog row, the
change and a decisions.md entry. Spec status values: draft, decided,
in progress, done, frozen. Unverified on main: long Debug run, route gates, 1 %
lows (backlog).

## Gates

Measured on the benchmark route, 2560x1440 native DLAA, GI on:

- Frame time: route average <= 8.3 ms (120 fps); heaviest segment <= 11.1
  ms (90 fps); 1% low >= 60 fps in every segment, hop frames excluded. 180
  fps is a stretch figure, not a gate. Proof of technique, not a merge
  gate.
- VRAM: resident <= 12 GiB (12288 MiB), the `Loaded: resident` line
  (first draw, far field included); transient peak <= 14 GiB (14336 MiB),
  the `TLAS:` and `Far field:` lines' peaks; device-local, at the showcase
  views, printed by every capture run; every spec states its VRAM delta.
  Main at d8440c4 loads the default scene (`--trees`) at 11370 MiB
  resident.
- VRAM figures predate vertex compression; the next GPU lane updates them
  from its `Loaded: resident` line.
- "Done" is judged by the user's eye on a showcase core of about 4 x 4 km
  (the 0.5 m relief patch), flying included; the world stays 15 x 15 km
  with 2 m terrain and a far forest backdrop (to be respecified).

## Motion performance (measured 2026-11-28 on main 1464302)

Release, `Render 2560x1440`, DLAA, GI on; report with every command and raw
line: `.superpowers/fable-review/reports/2026-11-28-motion.md` (main
checkout, git-ignored).

- Parity route with `--trees`: 29.63 ms average (33.7 fps), heaviest
  segment aerial 41.13 ms, 1 % lows 15.5-28.5 fps. Every gate fails.
- The same route without `--trees`: 8.99 ms (111 fps), 1 % low 74 fps. The
  trees cost about 20.6 ms; the cut to the gate comes from the tree passes.
- GPU-bound everywhere: CPU 0.3-0.5 ms.
- At user speeds (fly 30 m/s, walk 1.4, sprint 150, turn 1.5 rad/s) moving
  costs 0-1 ms more than still at the same poses. Cascade re-renders peak
  at 14.9-40.7 ms in single frames and pull the 1 % lows down. The parity
  route's 250-490 m/s hops overstate motion.
- scene early (8.5 ms route mean): 17-24M triangles at 3.69M pixels.
  voxel trees (6.1 ms): 0.35-0.46 ms per million quads, 12-25M quads at
  4-8x depth complexity. voxel bricks (5.6 ms, 21.7 at the high aerial
  view): one workgroup per voxel cluster (3.64M clusters at 2.3 voxels
  each); of the 21.6 ms there, 11 ms is the per-cluster terrain sun march
  past the shadow-height map's 4.1 km and 8.5 ms is listing work on idle
  lanes.
- In progress on branch `motion-perf` (`../meridian-motion`): cluster
  packing in voxel_bricks.comp (picture exact), then the far window of the
  terrain shadow-height map harvested from `archive/far-tier`.

## Voxel foliage (G1, merged 2026-11-24)

Plan, ledger and decisions: `archive/plans/2026-11-24-dag-voxel-foliage.md` and its
ledger; decisions.md "Voxels inside the cluster DAG", "Voxel-look" entries,
"Caster LOD of one texel in every cascade". The user's bar: voxels are not
noticeable in gameplay; the switch cannot be pointed at on foot or in
flight. Known gaps are backlog rows (crown coverage at the overview, hidden
cut, thin structure).

## State of main (fc2874d)

Native 1440p; DLSS Super Resolution DLAA default (own stable TAA =
fallback, Ray Reconstruction an A/B); raster cascaded sun shadows default;
GI probes default; reference path tracer (`--reference SPP`); Megascans
Trees under `--trees`; voxel levels inside the trees' cluster DAGs (G1),
casting into sun cascades 0-3, far field from the same voxelizer; volumetric
clouds; valley-anchored haze; geo channels and causal placement;
crown-specular and foliage specular antialiasing (on by default); leaf
light B, the crown light pair, GI canopy clumping, far sward canopy light
and the new default look (see "The lighting target"); the
visibility buffer design (spec only). Parity route baseline 27.9 fps with
the causal forest (accepted; backlog "Forest render cost after causal
placement").

## Workspace

- Worktrees: `git worktree list` (table above names the live ones; remove
  one once its branch is merged).
- Archive tags `archive/*` hold every parked, superseded or frozen branch
  (`git tag -l 'archive/*'`; `git checkout archive/<name>` to read one),
  among them `archive/clouds-25d`, `archive/clouds-25d-mip` (paused 2.5D
  clouds; volumetric kept), `archive/ground2` (natural terrain transitions
  WIP), `archive/ground2-cliffs` (non-repeating cliffs WIP).
- Old lane notes and tools from removed worktrees: `.superpowers/archive/<worktree>/`
  in the main checkout (git-ignored).
- Board: https://github.com/users/zye04/projects/1 (issues #1-#13, #16-#32).

## Unreal

UE 5.9.0 preview-2 at `~/Apps/UnrealEngine` + Linux Fab and Bridge
plugins; project `~/Documents/Unreal Projects/MyProject` (Python,
EditorScriptingUtilities, GLTFExporter enabled); packs Black Alder,
European Beech, European Hornbeam. Steps: docs/assets.md "Megascans Trees
from Unreal".

## How work runs

Since 2026-11-27 the director session drives up to four lane windows by
cross-session messages (no pasting between windows); at most two are
GPU-heavy at once, the others do CPU work (ports, reviews, docs, cooks).
GPU turns: one lock, not FIFO; release at most two lanes at a time, in
turns; a lane takes the lock per part of at most 5 launches and folds its
views into `--capture-views`. Verify every hash a lane quotes with git.
Lanes are started from `.superpowers/fable-review/prompts/*.md` (main
checkout, git-ignored) and report by a report file plus a message. Reviews
go to a lane window that did not write the code. Never Fable.

Close mode (2026-11-28):

- Limit open goals, not lanes.
- A goal is closed when the user has played it in motion and accepted it.
- Every parked branch gets a verdict at session end: finish, freeze under
  an archive tag, or delete.
- Motion performance before look work.
- Motion figures, never still captures alone.

The user's rules:

- Work fast and right; every milestone message carries an absolute
  local-time ETA. Kill dead ends after one try plus one variant.
- Don't start work the user didn't ask for; when asked to help choose,
  answer directly. Ask before deciding look questions; give a
  recommendation. Prove a look claim with a side-by-side capture.
- When the user reports a visual problem, fix it and verify it in the
  user's conditions (clouds drifting at `--time-scale 1`, mouse-like
  turns, interactive settings), not only static captures.
- Look target: `assets/reference/chlorophyll/` plus
  `assets/reference/target-meadow.png`; clouds stay volumetric.
- No frame-time limit while a look is being found; a general performance
  pass comes later; costs are still reported (user, 2026-11-26).
- Stability over sharpness; judge clarity in motion at user speeds.
- Reports: "status" = running and waiting work only; "overview" = done.
- Sonnet for mechanical work, Opus for look judgment and risky reviews;
  never Fable.

Every worktree or parallel run: no AI attribution in commits; commit
messages and temp files inside the worktree (`.superpowers/`), never a
shared scratchpad; every game run through `flock /tmp/meridian-gpu.lock`;
never `pkill`/`killall` or any name-pattern kill (stop only PIDs you
started); `assets/` is a symlink to `/home/zye/Projects/dev/meridian/assets`
(check the placement hash in `docs/reference/cli.md` before measuring); captures at
2560x1440 and GPU ms compared only with identical `Render WxH` lines (the
headless 1440p output when the monitor sleeps, memory native-1440-rule);
DLSS SDK reuse via
`-DFETCHCONTENT_SOURCE_DIR_DLSS_SDK=/home/zye/Projects/dev/meridian/build/_deps/dlss_sdk-src`;
new `.glsl` includes need a cmake re-configure; worktrees beside the repo,
never under `/tmp`; remove a worktree once its branch is merged.
