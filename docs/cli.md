# Playing, flags, pictures and measurements

    ./play.sh                      # the valley as it is played
    ./play.sh --hour 19 --dlss-mode balanced
    ./play.sh --editor             # the editor around the same game

`play.sh` holds the graphics card's lock while it runs. An unknown flag prints all there are.

## Keys

| Key | |
|---|---|
| WASD, mouse | move and look; Shift faster; Space and Ctrl up and down in flight |
| F | walk or fly. On foot Space jumps; stones over 0.4 m stop you, slopes over 50 degrees can't be climbed |
| E | push the stone in the middle of the picture |
| F2 | settings: search, change, save as a preset |
| G | the look: grade, sun, haze, glare, clouds, field of view |
| F3, F4 | performance overlay; record every frame's times to a CSV |
| F5 | next debug view |
| F6 | report: picture, debug views, the middle pixel and a command line that shows the same, in `~/meridian-reports/` |
| F7 | freeze time |
| F1 | in the editor: editor or game |
| N | panel for the neural rendering layer, if that is installed (a look reference only) |
| Esc | leave |

## Start flags

| Flag | |
|---|---|
| `--place NAME\|FILE.json` | a place of `content/places` (default `maroon-bells`) |
| `--camera X Y Z YAW PITCH` | where to start |
| `--hour H`, `--day-length MINUTES`, `--sky-place LATITUDE DAY MOON-AGE` | the day; `--sun X Y Z` and `--moon X Y Z` set them directly |
| `--weather clear\|fair\|scattered\|broken\|overcast\|storm`, `--weather-front SECONDS` | the weather; blending to overcast |
| `--wind SPEED[,FROM[,GUSTS]]`, `--wind-source X,Y,Z,RADIUS,OUTWARD[,SWIRL]` | wind |
| `--skies FILE.json`, `--cloud-volume PATH` | which clouds there are (default `content/skies.json`); one series everywhere |
| `--haze clear\|clean\|fair\|summer\|summer-hazy`, `--fov DEGREES` (across; 90 unless said), `--bloom INTENSITY SCATTER`, `--grade FILE` | the look |
| `--effects name=value,...` | single effects: `bloom`, `exposure-shade`, `aerial-distance`, `taa-stable`, `cloud-*` |
| `--dlss-mode dlaa\|quality\|balanced\|performance`, `--rr-preset D\|E\|F`, `--rr on\|off`, `--aa dlss\|taa`, `--render-scale S` | denoiser and upscaler |
| `--set KEY=VALUE`, `--settings FILE.json`, `--list-settings [text\|json\|markdown]` | any setting; the list is always up to date |
| `--windowed`, `--clouds on\|off`, `--time-scale X`, `--game-time S`, `--freeze-time` | |
| `--lone-tree PATH X Z` | one model from `assets/` on the ground, to look at |

`MERIDIAN_CONTENT`, `MERIDIAN_ASSETS` and `MERIDIAN_SHADERS` say where those folders are if not where the program was built. The
log is `~/.local/state/meridian/log.txt`; a `crash-*.txt` beside it says where the program went down.

Settings come in layers, the last wins: the code's defaults, `presets/baseline.json`, the grade file, `--settings`, `--set` and
flags, live changes. The console (editor) and F2 change them while the game runs; `help` in the console lists its commands.

## Pictures

- `--capture OUT.png --frames N`: one picture after N frames of 1/60 s each. `.pfm` keeps the light before the grade.
- `--capture-views FILE DIR`: many in one start. A line of FILE is a name and its flags, for example
  `cliff --camera 163 1127 185 -0.63 0.15 --hour 18.3 --frames 60`.
- `--capture-surfaces`: also distance, direction and colour of what each pixel shows. `--capture-records`: also all that rays
  can meet, as text, for `tools/scene-check.sh`.
- `--camera-velocity X Y Z`, `--camera-yaw-rate R`: the picture is taken in motion and ends at `--camera`.
- `--reference SPP --capture OUT.png --dlss-mode dlaa`: the truth to compare with: that many whole paths a pixel, no denoiser.
- `--debug-view base-color|luminance|normal|roughness|motion|depth|wind`.
- `tools/capture-sheet.py DIR` puts a folder of pictures on one sheet.

## Measurements

- `--benchmark SECONDS OUT.csv`: every frame's times at the game's own speed. `--route FILE.route` flies along a file of
  `TIME X Y Z YAW PITCH [LABEL]`; `--on-foot on` walks it.
- `--film FROM SECONDS OUT.film`: that part of it as pictures of half the size. It shows what single pictures can't: how the
  picture behaves at real speed. About 450 MB a second; write it to disk, not to `/tmp`.
- `--run-at SECONDS COMMAND`: a console command so long into the run.

## Shaders

While the game or the editor runs, a saved shader is compiled and swapped in at once; errors go to the console. New bindings or
constants need a rebuild.
