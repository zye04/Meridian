# Meridian's documents

Start here. A page is true or it goes: whoever changes something corrects its page in the same commit.

| Page | What it answers |
|---|---|
| [vision.md](vision.md) | What Meridian is for, and how good is judged. The owner's page; it wins over all others |
| [working.md](working.md) | How we work: the rules, when something is done, the checks |
| [engine.md](engine.md) | How the engine is built: folders, libraries, one frame, the conventions |
| [cli.md](cli.md) | Playing, keys, start flags, settings, pictures and measurements |
| [open.md](open.md) | What is known to be missing or wrong |
| [decisions.md](decisions.md) | Why things are as they are, newest last. Search it before trying something again |
| [assets.md](assets.md) | What lies in `assets/`, and how plants and trees are made or brought in |
| [designs/](designs/) | The plans behind what is being built, with their marks and where each stands: engine structure, sky, terrain and ground, plant cover, forest, eye, settings |
| [../content/README.md](../content/README.md) | Places, kinds and rocks as text: what the world is made of |
| [../tools/clouds/README.md](../tools/clouds/README.md) | How the clouds are grown |

One page for each part of the engine (light, sky, land, rock, plants, physics, world) is written when we next work on that
part, not before: nobody corrects pages written in advance.

**Older things.** On 24 December 2026 the first renderer, its test world and all documents about them were taken out. All of
it is under the git tag `before-cleanup-2026-12-24`:

    git show before-cleanup-2026-12-24:docs/history/decisions.md
