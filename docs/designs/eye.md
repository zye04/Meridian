# The eye: from light to screen

**Decided by the owner on 2026-12-24:** an eye, not a camera, since the monitor is to feel like a window; a component of the engine, not of the
game; real life is the model, not other games. A camera may take its place later, for a photo mode or another game.

## Three parts, each knowing only the one before

1. **Light:** what is there, in real amounts (cd/m2). The renderer's.
2. **Eye:** what somebody standing there would see. Knows the scene, no screen. Its numbers come from vision science.
3. **Screen:** the same impression on this screen: how bright it gets, how dark the room is, SDR or HDR. Knows no scene.

A game's **look** (`Grade`) lies between 2 and 3 and is empty unless the game says otherwise. Eye and screen have no look and name no place.

## The eye

| what | what is known | what we do | today |
|---|---|---|---|
| Used to brightness | follows the light on things, not their colour; seconds, then minutes for the dark (receptors 110 s, rods 400 s) | from the light alone (`histogram.comp` has it): illuminance, highlights only over a threshold; quick part and slow part | averages the picture, so dark trees make sunlit land too light |
| Used to the light's colour | cones by themselves (von Kries); outside nearly complete by CAM16, but in places, not all over; over minutes | CAT16, half for blue, a fifth for warm; sky and sun as a steady part; a limit; slower | in, but only from the view |
| Contrast | by day a screen of 200 cd/m2 needs the scene's own, one to one; only by night less (Kulikowski; Wanat and Mantiuk 2014) | straight; no `depth` | `depth` 0.35 makes the darks too dark |
| Strength of colour | grows with light (Hunt): the same colour looks 1.5 times as strong at noon as on 200 cd/m2, 1.3 under a dull sky, 1.06 at sunset, 0.8 at dusk (CAM16) | chroma times that factor, by the light of the moment | a fixed 1.2 |
| Glare | the eye's lens spreads some 8 % of a light over more than a degree; CIE's equation gives where (Vos and van den Berg 1999) | the bloom's levels weighted to that equation | 1.5 % by a kernel of our own |
| Night | rods take over: no colour, bluer, less sharp | stays | in |

CAM16's numbers are measured up to some hundreds of cd/m2; for noon they are carried further. So the factor is a setting (0 to 1), and the owner judges it.

## The screen

Straight up to a shoulder that only the brightest things reach, by the display's peak: one curve for SDR now and HDR10 later. Gran Turismo 7's published
operator (MIT; its notice goes with it) does that, in Rec. 2020, hue mostly kept, and brings numbers to check ours against. Table in log2,
129 a side; dither last. Room light and peak are the user's settings.

## Pass marks

- The operator gives the published code's numbers within 0.1 %; GPU and CPU agree; greys stay grey and never fall.
- Pure blue sky turns by less than 3 degrees up to white (today 12). In the picture: hue 270 to 288, strength 25 to 45 (photographs: median 275 and 36).
- Lightness within 6 of photographs: pale rock 66, red rock 42, meadow 46. Not for spruces before their own fault is mended (docs/open.md).
- Clouds keep a contrast of 0.06 in the view `clouds`. *Reached: 0.048 (0.057 before). More of it burns out the sky seen from the shade.*
- Filmed from shade into sun, a full turn, a stop, a day in a minute: no pumping, no colour that jumps.
- No measurable cost.

First try outside the engine (`~/Projects/dev/meridian-research/trials/eye/first.py`), today and the eye: pale rock 80 and 60, meadow 53 and 41, dull meadow 32 and 45,
sky hue 266 and 278, its strength 21 and 34, clouds 0.081 and 0.063.

## Where it stands (2026-12-24)

In: brightness from the light, the screen's operator, strength of colour, white made steady (`post/eye.h`, `Eye` and `Screen`; settings `eye.*`,
`screen.white`). The camera before it is there with `eye.on` off, F8 in the game, until the owner has judged at their own monitor; then it goes, with
`Exposure`'s parts for it, `straight`, `depth`, `hueHold` and AgX.

To come: glare by the CIE's equation; the slow part of getting used to the dark; dusk, where land now seems too light; HDR.

Measured in the engine: pale rock 64, meadow 45, dull meadow 44, blue sky 59 with strength 35 and hue 279, spruce 10. A full turn at 17:24 and a stop: the picture
still changes by 0.17 stops afterwards (0.45 with the camera). GPU time as before, within 0.3 ms.

## Judgement, not science

How far white is followed; how much of the colour's strength is given back; how much lighter than a white card's exposure (0.8 stops in the try).
No study found measured any of these outdoors against a monitor. Tone mapping was compared with real rooms (Yoshida 2005 and 2007), never with a landscape.

## Sources

Irawan, Ferwerda, Marschner 2005; Pattanaik and others 2000 (time). Vangorp and others 2015 (how locally eyes adapt). Wanat and Mantiuk 2014 (contrast between
bright and dim). van den Berg and others 2013 (CIE's glare equations). Yoshida and others 2007 (naturalness goes with contrast and detail in bright places). Chen and others 2026,
Chapiro and others 2026 (newest work on tone mapping: measures, and see-through displays). Patry 2021 (Ghost of Tsushima: exposure by illuminance). Yasutomi and others 2025
(Gran Turismo 7: exposure and white as part of it). Fry 2017 (Frostbite, slides only). Wronski 2015 (white balance in games). Filament. ACES 2. Copies: `~/Projects/dev/meridian-research/papers/`.
CAM16 and Barten's thresholds were worked with from their formulas, not read in the original.
