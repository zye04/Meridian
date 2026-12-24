# The camera: from light to picture

Researched on 2026-12-24 because the owner asked for it: "proper research just so our implementation meet the standards".
What decides here is what the best engines and the standards do, and photographs; taste comes last and is the owner's.

## What the others do, and where we stand

| part | standard practice | Meridian | |
|---|---|---|---|
| Order | exposure, white balance, grade, tone mapper, display's curve, dither (Filament; Ghost of Tsushima; Gran Turismo 7) | the same; local exposure before the grade | meets it |
| Grade table | indexed in a log-like space; 33³ at 10 bits is the industry's size (Frostbite) | log2, 129³ at 16-bit float | finer |
| White balance | cones' space, von Kries (Tsushima: Bradford); automatic from light, not from the picture's colours (Wronski), limited; Gran Turismo mixes the view with sky and sun, since the view alone wasn't steady | CAT16, from the light alone, partly | **missing:** a steady part from sky and sun, a limit, a test in motion |
| Exposure | by illuminance, luminance only for highlights over a threshold (Tsushima: metering the picture makes albedo and exposure chase each other); Filament calls the usual way "not entirely correct" and the right one too dear | averages the picture: dark trees make sunlit land too light | **to change:** we have light and colour apart for nothing |
| Night and dusk stay dark | "Life doesn't always want to be properly exposed" (Gran Turismo) | dusk fade, rods at night | meets it |
| Tone curve | straight in the middle, S only at the ends ("linear mid-tone is crucial for realism", Gran Turismo); one curve for SDR and HDR by the display's peak | straight, `depth` in the darks, no peak | **to change** |
| Hue | mostly kept, some shift left, since full keeping looks unnatural: 0.6 keeping in Frostbite and in Gran Turismo 7; ACES 2 keeps it all | 0.6 as well, but in Rec. 709, where strong colours bend most | **to change:** in Rec. 2020 |
| Colour of the sky | from the light | the grade turns blues by -10 degrees | **fault,** see below |
| Local exposure | bilateral grid (Tsushima, Unreal) | bilateral grid | meets it; look for halos |

Hue of a sky blue at half, once and twice white, shift in degrees (OKLab): ours -12, -14, -29; ACES 1 (Hill's fit) -2, -5, -9; AgX -2, -4, -6; Gran Turismo 7
-1, -1, -17. The sky in photographs: hue 258 to 288 (CIE Lab), median 275; ours 266, without the turn 275.

## What gets built

1. **Exposure from light.** EV100 = log2(E x 100 / 250), E the illuminance on what is near the camera (the light `histogram.comp` already
   finds, times pi); highlights over a threshold still hold it down; about a stop over the grey card, so that ground of 0.17, 0.07 and 0.025 comes out at
   L 66, 44 and 27, as in photographs. Dusk, night and shade keep their limits.
2. **White balance made steady:** a part from sky and sun in the open, slower than brightness, held near the colours daylight has.
3. **Tone mapper:** Gran Turismo 7's published operator (MIT, Polyphony Digital 2025; its notice goes with it), in Rec. 2020, with the display's
   peak as a number: SDR now, HDR10 later by another number. `straight`, `depth` and `hueHold` go.
4. **Grade:** starts neutral, without the turn of blues. Then small steps beside photographs, for the owner's eye.

## When it is good enough

- Our operator gives the published code's numbers within 0.1 % (unit test), and the table on the GPU the same as the CPU.
- Greys stay grey at every brightness and never fall; a sky blue up to white turns by less than 3 degrees.
- Lightness within 6 of photographs for sunlit rock (66 pale, 42 red), meadow (46); hue of the sky 270 to 288. Spruces (22) once they send back enough light.
- Clouds keep their shading: contrast 0.06 or more in the view `clouds`.
- Filmed: from shade into sun, a full turn, a stop. No pumping, no change of colour that catches the eye.
- No measurable cost.

## Judgement, not standard

- How far the eye gets used to a light (half for blue, a fifth for warm). Papers say that it is partial and that people prefer it partial (72 % of trials
  against fully neutral, one study), but give no number for shade or sunset.
- One stop over the grey card, and everything in the grade.

## Sources

Yasutomi, Suzuki, Uchimura, SIGGRAPH 2025 (Gran Turismo 7, slides and code). Patry, SIGGRAPH 2021 (Ghost of Tsushima). Fry, GDC 2017 (Frostbite; slides only, no
transcript). Filament's design document. ACES 2 documentation (its curve's formula wasn't in the text read). Unreal 5.9 documentation (names no metering by
illuminance; its local-exposure page was empty). Wronski 2015 and 2016. arXiv 2507.01342 and 2504.05623. Copies: `~/Projects/dev/meridian-research/papers/`.
