# Chlorophyll Engine: new material search, 2026-12-02

Result: no post or video after 2026-11-26 found (channel list read via
r.jina.ai proxy: newest video is 10M Trees, 2026-11-17; 45 videos, 17.5K subs).
New to us: the video descriptions (section below), mainly the far-forest proxy
tile statements. No technical video on an individual system exists yet. Searched with several queries
(Chlorophyll Engine, Toni Macaroni, ToniMacaroniy, with voxel, GI, FAQ, HLOD,
clouds, Godot meshlet / visibility buffer, reddit, youtube).

## His own words (new since 2026-11-21)

None found. Only X search-result snippets (page not fetched, so not verified):

- https://x.com/ToniMacaroniy/status/2117284261380432234: "Going to upload a higher quality less compressed showcase of my engine on youtube (probably) tomorrow" (snippet; date unknown, before the 4K post)
- https://x.com/ToniMacaroniy/status/2117711942081020027: "As promised the 4K 60FPS showcase of the engine." (snippet)
- https://x.com/ToniMacaroniy/status/2113305054639784159: "Have been working on various thing including a (hand crafted) engine for the past 7 months with the goal of large forests with highpoly vegetation (around 1M instances * 4M tris in this case). Haven't really been motivated to post on X lately, but I will go into more detail soo…" (snippet, cut off; nothing technical beyond what we hold)

## Video descriptions (read through r.jina.ai proxy of YouTube; fetcher limited to short verbatim quotes, the rest is paraphrase, so re-read the URL for exact text)

### [Chlorophyll Engine] 10M Trees - 15km² Test, 2026-11-17, https://www.youtube.com/watch?v=VC_NUxbeA0E
Verbatim fragments:
- "pushed the world to 10 million trees over 15km² now without much cost added (other than the pure shading cost)"
- "after a certain screen footprint individual instance data gets streamed out of the gpu, only the voxel hierarchy of the tile gets traversed"
- "since the proxy tiles are unique they cost VRAM and disk space"
- "Currently those proxy tiles are being built on the player hardware."
- "Rivers and paths are still meshes/terrain-splats since I have no procedural path concept in the engine yet"
Paraphrase: per-tile proxy rendered as one aggregate from a voxel hierarchy; building on player hardware keeps release builds small and allows a lighter (e.g. 2D) representation on low-end; also landscape rework, colour and post-processing tweaks, "more natural clouds", rivers and cliffs, walkable hiking paths. Pinned comment by him: the FAQ is posted in part because the full version exceeded the description limit (that is the 2026-11-26 FAQ we hold).

### Custom Engine Forest Showcase, 2026-11-03, https://www.youtube.com/watch?v=uR5EvBWxN14
Paraphrase of description: about 8 months, away from Godot; CLOD virtual geometry with voxel far representation (no impostors); screen-space + voxel GI, no raytracing; proxies without instance data for very distant objects; expressive weather as a goal. Pinned comment as already held.

### Godot era (paraphrase; his statements, 2025)
- [Godot Forest] SSILVB test, better LOD transitions and optimizations, 2025-11-19, https://www.youtube.com/watch?v=8v5MoWP-pzc : SSILVB added as a compositor effect, crude GI, ~0.7 ms, darkens forest interiors, offered as an alternative to UE's far-distance SDF AO; LOD transitions reworked because Godot's fade toggle breaks shadows and forces the alpha pass; alpha test only in the prepass, simpler shadow/prepass shaders, simplified grass meshes, cheaper pixel shader for large on-screen objects.
- Screen Space Shadows and Micro Shadows test in the forest demo, 2025-11-08, https://www.youtube.com/watch?v=CMWszy3fl9E : ground vegetation not drawn into the shadow map; screen-space shadows blended with existing shadows, AO and an NdotL term to remove artifacts; per-object control from an extra buffer written in the pixel shader; compute-based, loosely follows Bend Studio's implementation.
- [Godot Forest] Added forest ground, rivers and POIs, 2025-09-29, https://www.youtube.com/watch?v=E2tYCJ-Xwn0 : forest ground for dense forests, rivers, POIs.
- Realistic forest environment showcase in Godot (V2), 2025-09-14, https://www.youtube.com/watch?v=dEfONXd3zBc : only first paragraph read (rest truncated): "As part of a game I'm working on, I have been experimenting with how much Godot can suit my graphical needs."

## Third-party coverage (not his words; no quotation marks from him in any)

- Wccftech, Sebastian Castellanos, 2026-11-04: repeats the figures we hold (130 fps avg at 1440p on RTX 3080, 80 dense forest, 200 aerial; CLOD, voxel far vegetation, proxies, screen-space + voxel GI). Its own remark: lighting "reminiscent of" SVOGI as in KCD2. Image text "3 million trees", "~4 million polys each".
- GameGPU, Maxim Boldson, 2026-11-05: same figures; says 8 months; native image.
- 80.lv, Amber Rutherford, 2025-08-05 (Godot era): 60 fps capped / ~170 fps uncapped on RTX 3080; Terrain3D plug-in, volumetric clouds, heightmap/colour map/grass density from Houdini, tree and rock points in a binary file read by a Godot script, grass as GPU particles. Paraphrase only.
- custommapposter.com (copy of the playstylegame article): quotes only anonymous commenters; nothing from him. Its "last updated" stamp is 2026-12-03, treat as unreliable.
- hwupgrade.it (Italian) listed by search, not fetched.

Discrepancies in press: 7 months (X post) vs 8 months (his YouTube reply); "3M trees" (press) vs 10M trees 15 km² (his video title).

## Unread

- X pages (HTTP 402): the three status URLs above and https://x.com/ToniMacaroniy
- https://www.youtube.com/watch?v=WZ47TIDpAFw (Short, "A game engine for rendering dense forests"): not read
- Direct youtube.com fetches fail ("Header overflow"); read only via r.jina.ai proxy. Channel Videos tab showed 30 of 45 titles; 15 older ones unseen. Nitter, Invidious, Piped: unusable. Full text of the V2 Godot description unread.
- 80.lv piece (2025-08-05) has no quotation-marked statements from him, only the author's paraphrase
- https://playstylegame.com/article/toni-macaroni-s-custom-engine-a-stunning-forest-showcase (redirect, not followed)
- https://gaming.hwupgrade.it/news/videogames/chlorophyll-engine-fa-paura-ai-tripla-a-10-milioni-di-alberi-su-15-km-con-una-grafica-pazzesca_162431.html
- https://shazoo.ru/2026/11/10/193790/ (Russian press, no tech detail per search summary)

Not related: github.com/paper-cloud-studios/ChlorophyllEngine (a 2D Odin engine), conceptsgame.io.

## Next if someone with a browser can

Check his X timeline and YouTube channel video list for posts after 2026-11-26; the FAQ video link was never given to us.
