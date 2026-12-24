# What the world is made of

Text, in the repository: this is the part that outlives every renderer. Heavy files (heights, models, scans) stay in
`assets/`, which is not in the repository, and are named from there.

| Folder | One file says |
|---|---|
| `kinds/` | what one kind of stone or plant is, wherever it stands: its model, size, how it leans, whether it stops who walks into it, and where it came from with its licence |
| `rocks/` | how a kind of rock is built: its beds, cracks and colours (`terrain/rock.h`) |
| `trees/` | what one kind of tree is: how it lives (`life`: what it likes, how tall, how close), its shapes for every height, and where it came from (`forest/species.h`). `tools/tree-survey/teach.py` finds the numbers of a life where real trees were surveyed |
| `places/` | a piece of land: its heights, what lies on it, and which kinds stand where and why |

    ./build-release/game/game --place maroon-bells

- **`id`** of a kind is for ever. To rename one, put the old name into `"was": ["..."]`.
- **`layer`** in a place is a number for ever, too. Which squares have a stone hangs on it, and later saves name things by
  it. The order of the list means nothing; a new kind takes a number nobody had, an old one is never given to another.
- A cause's range has four numbers: from the first to the second the kind comes, from the third to the fourth it goes.
  `steepness` in degrees, `debris`, `water` and `stream` from 0 to 1, `altitude` in metres.
- A field that doesn't exist is an error, not ignored: a typing mistake would only look like a weak effect.
- Licences: `cc0` (may be given away), `credit` (with the author's name), `ship-only` (inside a game, never as files), `own`,
  `check` (not known yet).

What each field does: `engine/include/meridian/terrain/place.h` and `ground_cover.h`.
