# Archer: design notes (Dec 2026)

A Saturn game set in a cave system, lit by exactly one light: a flaming arrow nocked in your bow.

- You carry the arrow as a torch.
- When you shoot it, you watch the light streak away until it hits something and goes out. Then you light another.
- **The game (31 Dec 2026):** escape the cave, as horror.
  - One connected map, laid out like a 3D Metroid. No ladders: you can always walk out of anywhere, if by the long way round.
  - Drops are one-way short cuts, and a way to hide good things in plain sight: seen from the ledge, reached the long way.
  - A cave can pass under another: about 6 m from floor to floor (a test level with a 7 m crossing passes the walk test).
  - The plain arrow never runs out. Special arrows are limited.
  - Spiders, bats and the odd ghost. Now and then something bigger ends a "level": it stays put and spawns other things.

It builds on the radiance lighting from *A Christmas Carol*. Read these first:
- `C:\Users\Sean\Downloads\Christmas Carol\docs\lighting\README.md`: how it works, what it costs, and lessons learned.
- The same folder's `ideas.md`, idea 3: the true multiply towards black, the VDP2 facts checked against the manual, and the palette-bank alternative.

So far there are PC mock-ups and Saturn test discs, and a cave to walk about in (spike 6), no game. Each section ends with what to test; the spike order at the end says what's done.

---

## 1. Light without gouraud: darken each quad towards black

**The idea.** Drop VDP1 gouraud entirely.
- Textures hold the colour of the flame at full strength.
- Each quad is darkened by its brightness, all the way down to true black.
- This is a true multiply, so texture detail fades in the dark, which gouraud's add never did.

**Why the darkening must ride in the pixels.**
- The radiance data and each quad's link to it live on the CPUs, in our own structures, and compute a brightness per quad each frame.
- But the VDP2 never sees quads. It only sees the VDP1's 16-bit framebuffer pixels, so the level has to be in those 16 bits.
- RGB pixels (15-bit 5:5:5) carry no selector: they all share sprite ratio register 0, one level for everything.
- So a per-quad level means palette sprites. The CPU writes one word per quad per frame into the VDP1 command table: its colour bank. That word holds the bank, the CC bits, or both, and every pixel of the quad then carries them.
- There's no 24-bit VDP1 mode. But CRAM mode 2 holds 1024 colours at 8:8:8, so the palettes can be 24-bit, which gives smoother dark ramps than 5 bits a channel. It halves the colour count, so it's a trade-off to test.

**Two ways to darken a quad.** Both are flat per quad, and both need palette (colour-bank) sprites.

**(a) VDP2 colour calculation against the black back screen.** This is what you described, and the system Sega suggests for depth fog.
- The ratio has 32 steps. But a quad doesn't carry a ratio: its CC bits (at most 3) pick one of **8 ratio registers**, and each register holds one of the 32 steps.
- So all 32 levels are available, but only 8 at once. Re-pick the 8 every frame to suit the view.
- Rewriting the registers between scanlines (an H-blank interrupt or SCU DMA) would allow 8 per band of lines. That's fiddly, so keep it in reserve.

**(b) Darkened palette banks.**
- CRAM holds N darkened copies of each material's palette, and the quad's colour bank picks one.
- That gives up to 32 levels or more, limited only by CRAM.

**Recommendation: (b), palette banks.**
- **The water plane (§6) needs the colour calculation.** Option (a) blends a sprite with whatever is directly beneath it. That's black almost everywhere, but beneath a rock standing in the water it's the water plane. The darkening would then mix in water instead of black.
- **Banks keep the blend free.** With palette banks, the colour calculation stays available for the water's translucency.
- **Banks don't have to be grey.** A bank is any precomputed ramp, so the dim end can fall off to a warm orange and then a cold near-black, instead of plain grey.
- **Free exposure control.** Add a global offset to every quad's bank index, and you have eye adaptation:
  - With the arrow close to a wall, the near wall doesn't blow out.
  - When you're standing in the dark, the distant arrow-lit cave reads brighter.

**Banks don't multiply with the angle versions (§2).**
- The versions live in VDP1 VRAM. The palettes live in CRAM, on the VDP2.
- All 17 versions of a material share one palette, so the banks cost CRAM per *material*, not per version.

**A hybrid is possible.** Use palette banks for coarse steps and the 8 ratio registers for fine steps between them, on quads with no water behind them.

**Chosen after the simulator (`tools/sim`), Dec 2026: halving copies plus a near-black register.**
- 2 copy bits pick a palette copy at 100, 50, 25 or 12.5%.
- 3 CC bits pick a register: 7 registers step evenly through one halving, and register 8 is set to about 2/32.
- So every copy also has a near-black step, and the light fades out through about 3%, 1.5% and 0.8% instead of stopping.
- Below that the quad isn't drawn, and the black back screen shows.

**Spike 5 recommends replacing this with palettes alone (§6), smoothed by gouraud, which the real chip allows (above §2).**

**What this scheme costs the water (§6).** It uses the VDP2 colour calculation that the recommendation above wanted kept free. The two can share it, within limits (register facts from the VDP2 manual, ch. 9 and 12; still to be proved on hardware):
- **Pixel layout: sprite type 0,** with 3 ratio bits and 11 colour bits. Mixing in RGB sprites (the gouraud hands) takes the top bit as the format flag, which leaves 1 usable priority bit: real or reflection.
- **RGB sprites always use priority register 0 and ratio register 0.** So register 0 is the full-brightness step, and priority 0 is the real cave.
- **The water must be nearly black.** Dimmed rock in front of it blends towards the water's own colour, not towards black.
- **Reflections get the palette copies only.** Under the water the top layer's ratio applies, so their register steps are lost. Spare CRAM could give them about 8 copies instead of 4 (§2 no longer needs it).

**Decision (Dec 2026): no vignette.** Tried in the simulator: the smooth rings show hard edges, and they lose the register step beneath them, so they only worked with stippling. Dithering on the Saturn is off the table, given its history against the PlayStation. The notes below are kept for reference.

**A vignette as a VDP2 layer.** The VDP2 has no layer with alpha varying per pixel:
- A layer's blend ratio is one value for the whole layer.
- Per-dot colour calculation is only on or off.
- Only the top two layers blend.

What it can do:
- **(a) A stippled black layer on a spare NBG layer, with no colour calculation.** Dots get denser towards the edges. Where a dot is opaque it shows black; where it's transparent, the sprite stays the top layer, so its own darkening still works. A CRT blurs the stipple into a soft fade. This is the best fit.
- **(b) A black NBG layer at one ratio, limited to a ring by an ellipse-shaped line window.** It's smooth, but inside the ring the sprites lose their register darkening (only the top two layers blend), so only the coarse palette copy survives there. It's one strength only.
- **(c) Folding it into each quad's level.** It's free, but flat per quad, so it doesn't read as a vignette. The simulator showed that.

**The cost of banks is CRAM.** It holds 2048 colours.
- Example: 3 materials × 32 colours × 20 levels = 1920.
- That leaves room for the flame, the water and the HUD.
- With so few textures, this fits. Colour depth per material versus number of levels is the trade-off to test.

**A side effect: darkness is free culling.**
- A quad whose brightness falls below the lowest bank is black, so don't draw it.
- The cave's far plane is the edge of the light.
- That's the main VDP1 saving, and you'll need it for the reflections (§6).

**The risk is visible steps between neighbouring quads.**
- Light varies slowly, so with 20–32 levels it should be fine. It needs testing.
- Smaller quads near the camera help.
- So does working out direct light per quad rather than per patch (§3).

**Test:** a PC mock-up first, as Christmas Carol's `texture_samples.py` did. Show a cave corridor with per-quad flat levels at 16, 24 and 32 banks, with 0.5 m and 1 m quads. No Saturn build is needed to judge the look.

---

### Smooth darkening: gouraud through the palettes (Dec 2026, works on the real Saturn)

**The trick.** Gouraud adds to a pixel's three 5-bit fields, whatever they mean. So lay the palette out with the brightness in the low 5 bits and the texture's colour above them. Gouraud's "red" then slides each pixel from one darkened palette to the next, and green and blue are left neutral.
- **It's still a true multiply to black.** Nothing is added to the colour itself, so there's none of gouraud's washed-out look.
- **It suits our light.** The levels are close to even steps on the screen, so a straight slide between two corners is an even fade.
- **How:** textures use the VDP1's 16-colour look-up table, one per material (and one for its reflection), pointing at brightness 16. A corner's gouraud value is then its level, 0-31. Creases over 50 degrees keep their edge.
- **Cost:** no extra drawing time and no extra colour memory (512 a material). About 6 ms more CPU in the worst frames at detail 2 (27.6 ms against 21.5), as light is worked out at corners instead of quads. Detail 1 is 22.1 ms, and may be enough now that the edges are gone.
- **It works on the real chip.** Sega's manual says gouraud on palette pixels is "not guaranteed", but on Sean's Saturn (30 Dec 2026) it looks as it does in Mednafen.
- **The dark end needs its own curve.** Even ratios down to 5.1% left a cliff: from black to the first level, 14 of the 16 colours lit up at once, so blocks of wall popped in and out as the flame flickered. The levels are now even steps of the fourth root, down to 2.2%. Rock dissolves speck by speck (about 5%, 28%, 66%, 90%, then all of its texels lit), and the bright steps are still finer than before (8% against 9%). It costs no time or memory. `BRIGHT=n` holds the flame at any level to check it.

**Do more levels help? Hardly.** 55 flat levels against 31, same range, two materials:
- The extra levels are real: averaged over a texture's 16 colours, nearly all 55 come out as separate, even steps, in spite of 5 bits a channel.
- But they don't show: the picture changes by 0.7 of 255 on average, 8 at most. The edges between quads are differences in light, not rounding. Gouraud removes them; levels don't.
- Gouraud can't have more than 32 anyway: the field is 5 bits.

**To use later: change the palettes while the game runs.** The brightness curve is only data, so rewriting it recolours all the rock at once.
- **A gas** that lifts or tints the black level, so the dark turns murky green instead of black.
- **Another flame colour,** changing the white level and the tint of everything it lights.
- **Exposure** (eyes adjusting) needs no rewriting: add an offset to every level.

---

## 2. Fake normal maps: one texture per light angle

**Dropped (spike 2, Dec 2026). Each material gets one plain texture.** The user's verdict: at this texel resolution everything is crushed.
- **What was tried** (`tools/normals`): a real plane shaped from the normal map, rendered in Blender from 41 angles with the held light, each view squared back up to a texture. On a spinning asteroid, each quad picks the view nearest its angle to you.
- **The method worked; the result didn't show.** Every pick was right to within 3°. But with the light by your eye, the views from square-on to 45° differ by only 2-4 levels of 255. The one change you could see was 60° to 75°, which jumped by 42.
- **The cost was high:** 41 views at 16 colours is 82 KB of VRAM a material, against 2-4 KB for one plain texture.
- **What that frees:** most of VDP1's texture memory, for more materials and variety, and CRAM for the water's reflections (§1).

The original plan is kept below for reference.

**The idea.**
1. Take good stone and ground PBR sets (albedo, normal, roughness, AO, height).
2. Pre-light each one from several directions.
3. In the game, pick the version that matches where the light is relative to each quad.

**How to render them.** Relight in numpy straight from the PBR maps. No Blender is needed, and it's exact.
- Light each texture *in texture space*, so the camera is head-on and the image stays a flat texture.
- The VDP1 does the perspective when it maps the texture onto the quad.

**Which angles.**
- **Diffuse light depends only on the direction of the light in the quad's own frame,** not on where the camera is. So:
  - 1 head-on version.
  - 8 directions × 2 tilts (around 35° and 65° off the normal).
  - That makes 17 versions per material.
- **In the game,** each quad has its baked u/v axes. Two dot products with the direction to the light pick the version. That's cheap, done per quad per frame.
- **Bounced light has no direction.** Quads lit mostly by bounce, far from the arrow, use the head-on (ambient) version.
- **Normalise every version to the same mean brightness as the flat texture.** The variants should only move light around within the texture; the radiance sets the overall level. This is the same mean-aware rule that Christmas Carol's gouraud lookup table used.

**Memory.**
- A 64×64 texture at 8 bits is 4 KB, so 17 versions are about 70 KB per material.
- At 4 bits, it's half that.
- With 3–4 materials that's about 200–280 KB of VDP1 VRAM (512 KB). Tight, but it fits with so few textures. 4-bit textures or 32×32 versions for the steep tilts give slack.
- All versions of one material share one palette, quantised together, so the palette banks from §1 apply to every version.

**The risk is popping** when a quad crosses from one version to the next. Hysteresis helps; so would more tilt steps, if VRAM allows.

**Status (Dec 2026):** the first try in the simulator didn't read as normal mapping. It gets its own spike (spike 2).

**Why the first try failed.** The light-direction maths looks right from reading it. Measured on the three materials:
- **The held light hardly ever changes the version.** In a straight 2.1 m tunnel, 90% of the wall quads more than 2 m ahead see the light at over 50° off their normal, always from your side. They all sit on the 65° version facing you, so it reads as a fixed texture. Nothing moves, so nothing looks like relief.
- **The 35° versions are too weak:** shading contrast (std/mean) 0.09–0.14, against 0.12–0.19 in the albedo itself. The 65° ones reach 0.24–0.28.
- **The relief is too fine.** At 64×64 it's mostly texel-sized cracks, which read as noise at 320×224. There are no big lumps and no cast shadows.
- **Highlights clip:** 3–9% of the 65° pixels.
- **Not the palette:** the error from sharing 64 colours is only 5–15% of the image's contrast.

**What to try:**
1. **Better source relief.** Flatten the albedo, boost the large forms from the height map, and add cast shadows and AO. Leave headroom so highlights don't clip.
2. **Angles where the light really is.** Tilts nearer 50°, 70° and 80°, and more directions around, instead of 35° and 65°.
3. **Move the held light.** Hold it out to the side, and let it sway as you walk. A light at the eye hides relief, whatever the texture does.
4. **Palette normal maps, as the rival to stored versions.** Each texel stores a normal bucket and a shade (say 16 normals × 4 shades = 64 colours). The CPU then works out the palette for a light direction.
   - One texture instead of 17, and the light can turn smoothly instead of popping.
   - It costs CRAM: 2048 colours is 32 such palettes, shared between directions, materials and darkness copies. Quads have to share a direction, so that's the thing to test.
   - No cast shadows, only AO.

**Test:** in the PC mock-up, with one lumpy wall first (light sweeping past), then the tunnel, held and flying. Compare plain, stored versions, palette normal maps and a true per-pixel normal map as the target.
- **It passes if** you can tell it's on without being told, both walking and with the arrow in flight, and the pops don't distract.

---

## 3. A fully dynamic light

**How this differs from Christmas Carol.**
- There, the candle's shadows were baked for a grid of positions along the walk route.
- Here the light goes anywhere: carried, then flying.
- The cave is static, so the radiance links bake as before. Only the direct light has to be computed live.

**Direct light: "find the nearby faces and light them up."** This is your idea, and it's the right one.
- Each frame, every quad within range of the flame gets I·cos θ / d² at its centre, for sharp falloff.
- Every patch in range gets the same, which feeds the bounce.
- The bounce graph carries it on from there, one bounce per sweep.

**Shadows.** One observation saves most of the work:
- **While the arrow is nocked, the light is about half a metre from your eye.** Anything the light can't reach is almost always hidden from you behind the thing that shadows it.
- **So skip shadow tests while the arrow is held.** Use distance and angle only, and use the camera view's visibility.
- **Shadows matter once the arrow is flying.** That's when you're watching it light up distant spaces, and pillars cast long moving shadows.
  - Then test each lit quad or patch against a coarse occupancy grid of the cave, 0.5–1 m cells, with a 3D DDA walk.
  - Roughly: 300 rays × ~15 steps is a few milliseconds of one SH-2.
  - The arrow needs the same grid for collision anyway.

**How fast the light settles.**
- Direct light is immediate.
- Bounce follows at about 10–20 sweeps a second.
- An arrow crossing 20 m in half a second leaves a short glow behind it as the bounce catches up. That probably looks good.

**Test:** on the Saturn, after the chunk spike (§4): the direct-light pass plus DDA shadows, timed on the slave.

---

## 4. A random cave you can bake: prefab chunks with portals

> **Built, differently (spike 6).** The map is fixed, not random, so nothing here needs prefabs or portals: the whole cave is generated and baked at once from a short text file, then cut into chunks. Links between chunks are exact. What follows is kept in case random levels come back.

**Yes, chunks work.** This is how many roguelikes build levels (Spelunky's room templates, for example).

**The chunks.**
- Hand-made or generated offline, each with openings at standard positions and sizes.
- The game strings them together at random on a grid or graph.
- Each chunk's radiance is baked on its own, offline.

**Rotating or mirroring a chunk keeps its bake.** Links are relative to the geometry. Caves only rotate about the vertical axis, so that's 8 orientations of each chunk for free. Mirroring also flips the left/right normal-map versions.

**Light across the seams: portals.**
- Each opening is a virtual node in both chunks:
  - In chunk A's bake, rays that leave through the opening hit a **portal cluster**.
  - In chunk B's bake, the same opening is a **portal patch** that gathers light from B.
- At runtime, B's portal-patch value is A's portal-cluster output, and the other way round.
- So each opening acts like a window that glows with whatever the far side shows it.
- Direction is lost through the opening, so make the openings narrow throats, which caves naturally have.
- **Direct light crosses the seams exactly.** The occupancy grid (§3) is global, so only the bounce is approximated at a seam.

**What runs.**
- Only the chunk you're in and its neighbours run the bounce. Further chunks are dark anyway.
- At, say, 400–600 patches × 32 links per chunk, three active chunks are 40–60k links.

**A wilder option: bake on the Saturn during a "descending…" screen.**
- At 4096 rays a patch, one chunk is about 2M rays.
- At a guessed 1–2k cycles a ray on two SH-2s, that's tens of seconds. That's too long per chunk, but plausible at 256–512 rays (a few seconds).
- It would allow truly generated cave shapes rather than prefabs.
- Park it: prefabs first.

**Test:** three chunks with two throats, baked separately and joined. Check that light leaking through a throat looks right compared with a bake of all three together.

---

## 5. Fidelity and bake budget: the answers

**Was the bounce really that fast? Yes.**
- **Christmas Carol:** 519 patches and 10,736 links ran at 17–26 sweeps/s on the slave's leftover time.
- **The prototype,** with the slave dedicated to it, managed about 0.75M links/s.
- **Archer's budget:** with the slave fully on it at ~10–15 sweeps/s, that's 50–75k links active. Three chunks of about 500 patches is roughly what the CPU allows.
- **Memory** is 4 bytes a link, so 60k links are 240 KB. The memory notes in ideas.md (8-bit indices and weights) halve that if needed.

**But spend the fidelity on patch size, not reach.**
- With flat shading per quad, the patch grid *is* what you see, more than it was under gouraud, which smoothed between vertices.
- Go from 1.6 m patches to about 0.8 m, with a patch roughly per quad or two.
- Direct light per quad (§3) keeps the falloff near the arrow sharp, whatever the patch size.

**How long did the bake take? About 3 seconds.**
- That's 519 patches × 256 rays = 133k rays in Blender Python, about 23 µs a ray. The file timestamps of `faces.json` → `levelvis.json` → `bounce.json` show it.
- The candle-visibility bake took about 13 s more, and Archer doesn't need it.

**More rays: yes, thousands.**
- **Cost:** 4096 rays a patch for a 600-patch chunk is 2.5M rays, about a minute per chunk in Blender Python. A few dozen chunks take well under an hour, and much less with numpy or Embree, or in parallel.
- **It matters more now.** Each link is a hit fraction, so its noise is √(p(1−p)/N):

  | Link strength p | 256 rays | 4096 rays |
  |---|---|---|
  | 0.1 | ±19% | ±5% |
  | 0.02 | ±44% | ±11% |

- **Noise shows up as patch-to-patch blotches,** which flat per-quad shading displays more plainly than gouraud did.
- **Stratified rays** (a jittered grid over the hemisphere) cut the noise further, for nothing.
- **Keep the 32-link cap for memory and speed.** The extra rays just measure those 32 links properly.
- **Consider hierarchical clusters,** bigger further away, so faint distant light isn't dropped. See ideas.md idea 1.

---

## 6. A water plane with reflections: VDP2 RBG0

**Yes, it's affordable.**
- One rotation plane (RBG0) gives an infinite, perspective-correct water floor at no cost to the VDP1.
- It handles yaw and pitch. The camera doesn't need roll.

**Reflections: draw the cave mirrored below the water, then let the water blend over it.**
- **Sprite priority splits the framebuffer.** Each palette-sprite pixel carries priority bits:
  - Mirrored geometry is drawn at a priority *below* RBG0.
  - Real geometry is drawn *above* it.
- **Painter's order:** draw the reflections first, then the real cave. Real geometry above the water covers the reflections correctly.
- **The water has colour calculation on,** so at each water pixel it blends with whatever lies under it:
  - the mirrored cave,
  - or the black back screen where nothing is reflected.
- The chosen darkening (§1) uses the colour calculation too, so the water has to be nearly black and reflections lose the fine steps. See the limits in §1.

**Costs and catches:**
- **Reflections double the VDP1 work in rooms with water.** Darkness culling (§1) and drawing reflections only for nearby quads keep it in check.
- **The bake must split faces at each chunk's water height,** so the mirrored copy has no parts below the surface. Water height becomes a chunk property.
- **The flame reflects too:** a mirrored flame sprite.
- **The water's own brightness is the open question.** RBG0 can't take the per-quad darkening, so its surface would be evenly lit unless:
  - it's mostly dark and gets its light from the reflections, or
  - we find a per-line trick (line colour screen, or coefficient-table line colour). Start with "mostly dark".
- **Ripples:** scroll or wobble the RBG0 map, or the reflection offsets per line.

**What spike 5 found (Dec 2026, in Mednafen; `saturn/water`):**
- **Darken with palettes alone (recommended).** Rock textures drop to 16 colours, and each material gets 31 darkened copies, each a seventh of a stop darker, ending near 5%. The colour calculation is then the water's alone: reflections keep every step, and nothing leaks through dim rock.
  - 16 colours are 2-3 levels of 255 away from the 64, and the textures take half the memory.
  - 512 colours a material, so three materials and the water fit colour memory.
  - The weak spot is the darkest end, where 5 bits a channel leave few steps. The palettes round for hue, or dim rock turns green.
- **The water can be lit.** Each 25 cm cell of the plane's map picks one of 16 brightnesses by its distance from the flame, so the arrow lights the water as it flies over. That was the open question above. 1,511 cells take about 2 ms of CPU, in logs.
- **Ripples are palette cycling:** the texels hold a wave's phase, and turning 15 colours moves every crest. They don't bend the reflection, so the mirrored vertices sway instead, more the higher they are.
- **Cells outside the room are transparent,** so there's nothing behind the walls to leak or to show.
- **Dark quads now matter.** A pillar too dark to see still hides the lit wall behind it, so those are drawn plain black (flagged in the data). Walls with nothing behind them are still skipped.
- **The flame's reflection is flat palette colours,** as RGB sprites can't go under the water.
- **The VDP1 doesn't clear the bottom of the screen in time.** With libyaul's variable sync, the clear runs in vertical blank only and stops at line 198 of 224, so old quads flicker wherever nothing new covers them. The first command in the list now paints lines 160-223 clear (`WIPE_TEST` shows it, with and without `NO_WIPE`). Christmas Carol uses the same sync mode.
- **Which memory banks hold the maps matters, on the real Saturn only.** With VDP2 memory split in four, one map may be in A0 or B0 and the other in A1 or B1 ([VDP2 manual 3.2](https://www.infochunk.com/saturn/segahtml_en/hard/vdp2/hon/p03_20.htm)). The water's was in A1 and the text's in B1, and the TV showed each line of text as its first letter over and over. The water's map now sits in B0 and its characters in A1. Mednafen draws both the same.
- **The plane has to change on the same frame as the VDP1's picture.** It's worked out with the draw list and sent a picture later (`SYNC_TEST` checks it).

**Test:** on the Saturn, and on real hardware early, since priority and colour calculation are where emulators differ. One flooded room with a pillar standing in the water.

---

## 7. Glints on wet walls

**Parked.** It was planned on top of §2's versions, which are dropped. It could still work alone (one glint mask per material, moved by the view angle), but nothing depends on it.

**The idea.** Pick out the shiniest, highest spots from each texture (low roughness, high on the height map). Show them as white dots on the nearest wall quads, only where the flame's light would reflect back into your eye.

**Why it's cheap while the arrow is held.**
- The light sits at your eye, so a glint appears wherever a microfacet faces the camera.
- That depends only on the quad's angle to you, which is the same choice as the normal-map versions (§2).
- So **bake a glint mask per version** (17 per material) in the same numpy pass.

**Drawing them.**
- **Same corners, drawn straight after.** Each glint is a second VDP1 quad with the same four corners as the wall quad, drawn immediately after it. It rasterises identically, so there's no fighting.
- **Transparent everywhere else.** The mask is texel 0 (transparent) except the glints.
- **Kept white.** Its palette bank is pure white, not darkened. A few white banks give dim or bright glints with distance from the flame.
- **Only near quads get one,** within a few metres and brightly lit, so maybe 20–40 extra quads a frame.
- **They sparkle for free.** As you move, the versions switch and the glints jump between bumps. That's what wet rock does.

**The flying arrow.** The light then isn't at your eye, so pick the mask by the half-vector between eye and light instead. Or start with no glints from the flying arrow at all.

**Test:** in the PC mock-up (as §1 and §2). Judge the look before any Saturn work.

---

## 8. Things to add (the "am I missing owt?" list)

- **3D hands and bow, lit properly.**
  - **While nocked:** the arrow's position relative to the hands never changes. So bake their lighting from it completely, self-shadowing included, and scale it by the flame's flicker.
  - **Once shot:** fade to the radiance around you, read as an ambient cube from the nearby clusters, as Christmas Carol's arm did. It goes dark fast.
  - **The hands can keep gouraud.** They can be RGB sprites with gouraud, even though the cave uses palette banks. Smooth shading goes where it shows most, right in front of you.
  - **The flame:** full brightness on a bank of its own. Its flicker drives the light's intensity, which is cheap and adds a lot.
- **The moment of darkness** after a shot is gameplay:
  - Shooting is scouting: you see ahead, then you're blind until the arrow lands.
  - Arrows are a survival resource.
  - Something in the dark can use that moment.
- **Creatures** sample the radiance where they stand (nearest patch) for their palette bank. Their eyes are unlit, full-bright pixels that glint in the dark.
- **Exposure:** the global bank offset from §1.
- **Collision:**
  - Walking needs floor heights per chunk; caves have uneven floors.
  - The arrow uses the occupancy grid from §3.
- **Streaming:** chunks load from CD with their links. Two megabytes of work RAM holds a floor of chunks if links stay compact.
- **Sound:** fire crackle on the arrow, the bowstring, drips, cave tone. Where the BBC library is used, keep it out of the repo, as Christmas Carol did.
- **PBR sources:** Poly Haven and ambientCG are CC0, so they're safe for a public repo.
  - Keep the raw 2K/4K downloads git-ignored for size, with a fetch script.
  - Commit only the small generated versions.
- **Reuse from Christmas Carol:**
  - The SH-2 toolchain and `build.sh`.
  - The bench screenshot harness and the Mednafen setup.
  - `src/lighting/lighting.c` (portable fixed point).
  - The itch web page and the disc zip.
  - The lessons: no barrel shifter, and test on hardware via the Satiator.

---

## 9. What's hunting you: things on the walls

This leans towards horror: the moment of darkness after each shot is where the fear comes from.

**Spiders, or something like them, crawling on the walls.**
- **Lighting for nothing.** A creature on a wall takes its brightness from the patch it's on. It's also oriented by that wall's normal, so it can even use the same angle versions as the wall.
- **Eyes** are unlit, full-bright pixels: they show in total darkness and glint in the light.
- **Fear of the light is a natural rule.** They avoid lit patches, which the game already knows. They close in after a shot, and the next arrow drives them back.

## 10. Sound through the same graph

**Yes, the radiance graph can carry sound.** This is a known technique (acoustic radiosity), and the links already encode which surfaces can "hear" which.

**Volume round corners.**
- **Reciprocity: one pass serves every sound.** Inject "sound" at the *listener's* patches and propagate it a few sweeps. Each source's volume is then the value at its own patch, so one pass serves every spider at once.
- **Direction:** the neighbouring cluster or throat that delivers the most energy says where a sound is coming from, which gives the pan.
- **Cost:** it can run on clusters only, a few times a second, sharing the slave with the light.

**Echo and reverb.**
- **The bake gives the room size for free.** The average ray length around each patch is the local mean free path, which the bake measures anyway.
- **Sabine's rule** turns that into a reverb time per area (RT60 ≈ 0.16·V / (S·α), with the mean free path ≈ 4V/S).
- **Wetter surfaces mean longer reverb.** Rock absorbs little, so α can be per material.
- **The Saturn's sound chip (SCSP) has a DSP that runs reverb and echo programs.** Blend its parameters as you move between chunks: tight tunnels sound dry and close, big caverns ring.

**Why it matters here.** In the dark, you'll hear the things before you see them. Sound is half the horror.

---

## 11. Arms, bow and controls (31 Dec 2026)

**The rig** is `art/arms.blend`, made by `tools/arms/build_arms.py` and worked on by hand from there. One timeline, 30 frames a second, a marker for each part. Settle the animation there first, then port it.
- Low poly, after Lara's hands: fingers as one piece, and a thumb. 216 quads for both arms, bow and arrow.
- IK arms. The bow hand follows the bow, the string hand follows the string, and the limbs bend by how far it's drawn.
- **When the cave goes black, so do the hands.** Their light may be faked, but it must die with the flame.
- The flame is Christmas Carol's candle, noisier, and nothing else glows.
- **The draw is one long pull**, quick at first, then slower and slower, never quite stopping: it has to look like power building. No hold, no anchor.
- The bow sits to the right when drawn, clear of the middle of the screen.
- The string bends at two points, above and below the fingers, and lies in the crook of them: he sees it across his fingers, and from outside the hand hides it.
- The whole body is rigged, though the game only draws the arms: the chest and shoulder do the pulling, and the elbow ends up high and in line with the arrow.
- **The roll is a dive:** arms out, over on the shoulders, up into a crouch, and round to face behind while standing. About 1.1 s and 2 m. The arrow lies across the body, so the flame stays off the ground. The eye rides on the head. The game plays the animation's own path for the eye and the flame (`tools/arms/export_motion.py` writes `src/cave/motion.h`; run it after changing the .blend). A roll into a wall keeps the head on this side of it.
- **The quiver's on his belt, at the right hip,** open end forward. A quiver on the back is for travelling (and Hollywood), and this gives him a look of his own. A new arrow comes up from the hip.
- A new arrow is struck on a flint in the bow, like a match (agreed).

**Controls.** Modern by default, with up and down inverted (up looks down). The pause menu also has Decaffeinated (modern, but up looks up) and Retro. The pad is the second European one (the same as the first Japanese one).

| | Modern | Retro |
|---|---|---|
| Look | D-pad, all four ways | D-pad left and right only |
| Walk | Z forward, B back | D-pad up and down |
| Strafe | Y left, C right | L and R |
| Draw, and release to shoot | R | C |
| Roll: over and round to face behind | L | B |
| Prompts | A and X | |

- Holding longer shoots further, but not evenly: middle distance has to be quick.
- Retro has no looking up or down. Arrows leave on a slight upward arc, so power does the aiming.

**All three are built** (`saturn/cave`, 31 Dec 2026; checked by pressing every button in Mednafen, not yet run on the real Saturn).
- The draw follows the animation's curve: half power in 0.4 s, full in 2.3 s. Arrows leave at 7 m/s for a tap, up to 30 m/s.
- Looking stops at 65 degrees up or down. The roll takes 1.1 seconds, carries you 2 m forward and ends level.
- Turning the camera freely costs about 0.6 ms a frame more than turning it left and right only.
- **The arms are on the Saturn (31 Dec 2026).** They're only ever seen from his eyes, so `tools/arms/export_arms.py` works nearly everything out beforehand for 90 poses: where each corner is on the screen, how the flame on the arrow lights it (with shadows), how a flame ahead of him lights it, and which quads show, in the order to draw them. The console slides between poses. About 50 quads a pose, 156 KB. Run it after changing the .blend, or on a fresh copy, before building the cave (its output is in the git-ignored `saturn/cave/gen`).
- The arms' brightness follows the flame's flicker, its distance once it's shot, and whatever light is still bouncing about in that part of the cave. When the cave's black, so are they.
- **Almost no dark between arrows (2 Jan 2027).** 1.2 s was far too long: two or three bats or spiders will come at once. He reaches for the next arrow while the last is in the air (mostly out of sight), has it at the flint as it lands, and strikes as the old flame dies: a flash, a dip, then it catches. 0.4 s from spark to string. A shot at something close makes him hurry (`HURRY`), with a blink of black at most. Mid-roll it just catches. There's still only ever one light, so he can't shoot again until the last arrow's landed.
- A weak shot kicks the bow less than a full one.
- **The two CPUs now share the work by the clock.** Each frame they time themselves and the split moves so that both finish together. That paid for the arms: the heaviest views take 29.5 to 32.7 ms in Mednafen, and 30 fps needs 33.3.
- **Locked to 30 fps (2 Jan 2027).** On the real Saturn the cave ran at 30 nearly everywhere, and higher near walls, where a mix of 60ths and 30ths (41 fps) looked worse than a steady 30. Every frame now stays up for two fields.
- **First run on the real Saturn (2 Jan 2027, disc 1231-2236):** boots, the whole map can be walked with no gaps or stalls, never seen below 30 fps, no flicker from sharing the work, arms the same as the emulator, black is black.
- **The flame is puffs, left where they were made (2 Jan 2027).** Eight, rising and shrinking, each drawn three times: all the orange, then all the yellow, then all the white. So it stands up when you're still, leans when you turn or walk, and streams behind an arrow. In the bow it mostly comes along with you, or walking would put it in your face. A hit throws sparks. It can't be see-through: the Saturn's sprite chip can't blend over rock that's drawn with palettes.
- A new arrow comes up over four frames or so, not in one.
- **A long miss costs you.** You wait for it to land. If that turns out too harsh, drawing mid-flight could put the old one out and light a new one. Parked.
- Known: a black sliver can show at the screen's edge when you're pressed right up against rock (pieces that reach behind the eye are dropped).
- `saturn/play.py` presses buttons and takes pictures, for testing.

**Words.** *Nock*: the notch in the arrow's tail, and fitting it to the string. *Draw*: pull. *Anchor*: where the hand stops, at the cheek. *Loose*: let go. *Shaft, head, fletching*: the arrow's stick, point and feathers. *Grip, limbs, string*: the bow's handle, its two bending halves, its cord. *Brace*: at rest, strung. *Bracer*: the guard on the bow arm. *Quiver*: holds the arrows. *Cant*: tilting the bow sideways.

---

## 12. The map (2 Jan 2027)

- **A button.** The outline of the floor from above, in lines, north up. Everything waits while you look. It fits itself to what you've found; the d-pad slides it.
- **Light draws it.** A piece goes on once the flame, in the bow or in the air, has a clear line to it within 11 m. So shooting down a tunnel maps it.
- Gaps in the outline are ways you haven't been. Blue lines are ledges: one way. Paler is higher than you, redder is lower.
- **The cave may never cross over itself.** `make_cave.py` refuses one that does. The map needs it, and so do the shadows.
- **The prompt** ("A MAP", bottom right) shows after 12 seconds until you've opened the map once. After that it only comes back if you've gone a minute without lighting anything new: you may be lost.
- `tools/cave/make_map.py` makes the lines; `build/cave-lines.png` is the whole thing.

## 13. Shadows from a flying arrow (2 Jan 2027)

- **Only once it's left the bow.** In the bow it's by your eye, and hides its own shadows.
- **Seen from above, a shadow is only how far the light gets in each direction.** So that's found for 256 directions, each when it's first needed, through a flat map of how far the walls are. Then each corner is one comparison. A ray for every corner looked the same and took the worst view from 34 ms to 107; this takes it to 39, standing still with the arrow stopped in the air, and real shots there average 33.5.
- It ignores height: light from inside a low tunnel also reaches the cavern wall above its mouth. Nobody's likely to notice.
- The bounce uses the same shadows, so light no longer leaks through rock into the next tunnel.
- While the arrow's away, rock near you is cut a step coarser, which pays for some of it.

## 14. The beginning and the end (ideas, 2 Jan 2027)

Two exceptions to "one light":

- **Start at the bottom of a well,** with daylight from above. It never moves, so it can be baked: a fixed amount of light on each patch and corner, fed into the same bounce. Almost free.
- **End in a cave behind a waterfall, with a fire in it.** You put your arrow out there, scripted, with both lit for a while. A second moving light costs about as much again as the first, but a fire that stays put can be baked and flickered as one number, as Christmas Carol's was.
- **The back of the waterfall, as scrolling see-through quads?** Sprites can't blend over our rock (see the flame). Two ways that work:
  - **Best: make it the backdrop.** Leave a hole in the rock and put two VDP2 layers behind it, scrolling at different speeds and blended with each other. True blending, and it costs the sprite chip nothing. Rock, hands and fire all go in front of it properly.
  - Or quads over quads: one solid sheet of water, with see-through ones on top of it. They blend with the water, not the rock. Slow over a big area, as blending takes about six times as long a pixel.
  - Either needs a spike on the real Saturn first, as the layers compete for the same video memory as the text.

## Spike order

1. **PC darkening mock-up: done** (`tools/sim`). It settled §1.
2. **Faux normal maps (PC): done, and dropped** (`tools/normals`). Plain textures; see §2.
3. **Toolchain: works in Mednafen; not yet run on the real Saturn** (`saturn/boot`). The build, the bench and `lighting.c` came over from Christmas Carol. The disc also checks the two things spike 4 stands on:
   - `lighting.c` on the slave gives exactly the numbers the PC predicts, at 83 sweeps/s for 8,192 links (0.68M links/s, with the slave doing nothing else).
   - The darkening from §1: all 32 levels come out within about 3% of the prediction, and an RGB gouraud strip in the same picture keeps its full brightness.
4. **Darkening on the Saturn:** the simulator's tunnel with plain textures, plus one RGB gouraud quad standing in for the hands. Done when it matches the simulator on hardware and we know how many quads fit at 30 fps. VDP1 fill rate is the biggest risk in the project, so build no cave content before this.
   - **Status: built (`saturn/tunnel`), and runs fine on the real Saturn with both CPUs drawing (31 Dec 2026).** The timings below are Mednafen's; the real ones haven't been noted down yet. It matches the simulator: 98-99% correlation block by block, 6-8% darker overall.
   - Worst frames over the whole tunnel looking three ways, held arrow, bounce running on the slave:

     | Detail | Quads | VDP1 draw | Master CPU |
     |---|---|---|---|
     | 0: a quad a metre | 182 | 9.5 ms | 11.1 ms |
     | 1 | 249 | 9.0 ms | 12.5 ms |
     | 2: split in 4 within 5 m, in 16 within 2 m | 336 | 9.9 ms | 16.9 ms |
     | 3: twice those distances | 792 | 12.8 ms | 27.6 ms |

   - **Now on gouraud through the palettes (§1), with the new dark curve, and both CPUs drawing.** Worst frames, Mednafen. "One CPU" is the same gouraud before the work was shared:

     | Detail | VDP1 draw | CPU, one | CPU, both |
     |---|---|---|---|
     | 0 | 9.9 ms | 18.8 ms | 9.5 ms |
     | 1 | 9.5 ms | 21.1 ms | 10.2 ms |
     | 2 | 10.4 ms | 27.0 ms | 12.8 ms |
     | 3 | 13.2 ms | 41.2 ms | 19.6 ms |

   - **How the CPUs share it** (`_do_job` in both discs). Each takes half the vertices, then every other quad, and waits for the other: 0.2 ms at the view measured. They take turns at blocks of 16 draw commands, so nothing needs a lock, and which CPU gets which quad is fixed, so overlapping quads can't shimmer.
     - A corner is lit when the first quad that needs it is drawn. Lighting all 926 in the tunnel took 8 ms, mostly on corners out of sight.
     - The slave spends the rest of its frame on the bounce, in slices under 0.3 ms: 17 sweeps/s at 60 fps, against 59 when it did nothing else.
     - At each handover, empty the cache *and* tell the compiler (`FRESH`). Without the second, the slave read the light's position once at start-up and never again.
     - `ONE_CPU` builds give the same picture to the pixel. Mednafen does emulate stale caches (checked with a probe), so that's a real test.
   - X paints true black blue, to check where the dark really starts. Rock too dark to see is now drawn plain black when it's nearer than the flame, so a flying arrow's light can't show through a dark bend.
   - 30 fps is 33 ms, and drawing runs beside the CPUs, so all four fit, with room for shadows and creatures.
   - Darkness culling works: with the light held, about half the quads facing the view are too dark to draw.
   - The bounce needs one channel, not three, as each quad has one brightness (`src/lighting/mono.c`): 58 sweeps/s for 17,664 links, about 1M links/s.
   - Not in it: shadows for the flying arrow (spike 6).
5. **Water:** one flooded room with a pillar and a mirrored copy, on real hardware. Are the limits in §1 acceptable?
   - **Status: built (`saturn/water`), and runs fine on the real Saturn: all four darkening modes, and both CPUs drawing.** Still to note down: the timings it shows there.
   - **The limits don't have to be accepted: darken with palettes alone.** Sharing the colour calculation costs nearly all the reflections (4 mirrored quads left against 35, in the view from the ledge). Dropping the normal maps freed the colour memory to do without it: see §6.
   - Worst frames, looking round from six places with the arrow held, palettes mode. CPU includes lighting the water:

     | Detail | Quads | VDP1 draw | Master CPU |
     |---|---|---|---|
     | 0 | 193 | 13.3 ms | 16.2 ms |
     | 1 | 221 | 12.3 ms | 17.5 ms |
     | 2 | 285 | 12.5 ms | 20.8 ms |
     | 3 | 642 | 14.4 ms | 32.7 ms |

   - That was palettes mode on one CPU. **With gouraud and both CPUs** (as in spike 4 above), the worst frames are 13.0, 13.9, 16.5 and 26.0 ms of CPU at details 0-3, against 20.4, 22.3, 27.6 and 44.9 on one. The water's own light (up to 3.6 ms) is still the master's.
6. **The first cave** (`saturn/cave`, `tools/cave`, `levels/first.txt`), in steps:
   1. **The cave, and walking: built; passes in Mednafen, not yet run on the real Saturn.** See below.
   2. **Shooting, and shadows from the flying arrow: built (2 Jan 2027), see §13.** Settled first: the 3D artwork, light on the hands and bow, animation and controls. **Decision point: is shooting your only light fun?**
   3. **Creatures,** then **the sound engine.**

   **Nodes and tunnels.** A level is a text file: nodes (a place, a radius, a height, pillars) and the tunnels between them. `tools/cave/make_cave.py` makes everything else, in half a minute.
   - **Shape:** a smooth union of round shapes, roughened, meshed by dual contouring at about a metre a quad. Any junction works, and floor and wall share corners exactly. A `drop` is a tunnel that comes out high in a wall: a ledge to jump from.
   - **Chunks:** each node or 11 m of tunnel is one block in `CAVE.DAT` (51 KB on average, 80 at most): mesh, bounce links, a half-metre distance field for collision, and lists of what can be seen. The first cave is 27 chunks, 1.4 MB: more than fits in memory.
   - **Streaming:** 14 chunks are in memory, chosen by a list in each. Walking the whole loop non-stop, nothing near enough to be lit was ever late.
   - **Light across chunks needs no patching up.** Each has a slot in the light arrays that nothing loaded beside it shares, so its links are right the moment it's read.
   - **You can always walk out:** `tools/cave/walk_test.c` runs the game's own walking code from every place you can get to (5,056) and checks each has a way to every node. Run it after changing a level.
   - `build/cave-map.png` is the map.

   **Floors and walls.** The flicker where they met wasn't a gap. The VDP1 paints both quads along a shared edge, and which was last could change as you moved.
   - Drawing all floors after all walls is far worse: about 2,000 wrong pixels a view against 30, as far floors cover near walls (measured against a depth buffer, `tools/cave/look.py`).
   - Instead a floor counts as 25 cm nearer than it is, so it always wins its own edge and never covers a wall in front.
   - Splitting badly bent quads into triangles took the 30 down to 4.

   **Speed** (Mednafen, detail 2, four ways from 87 stops): 13 ms of CPU on average. The worst view, into the cavern from the west, is 31 ms standing still and 36 in the survey, which jumps about. The slowest second of a walk round was 30 fps. VDP1 draw is 10 ms on average, 15 at worst.
   - Drawing is by cell (about 40 quads): the list for this 10 m2 of floor, then the view, then the dark. Each CPU takes whole cells, shared out by cost, and works in its own cache.
   - Rock over 8 m from the flame is relit every fourth frame.
   - Where the worst frame goes: splitting near quads 9 ms, lighting and listing the rest 9, turning corners 7, finding which quads face you 3, choosing cells 2.
   - Low work RAM costs only about 1 ms against high, so chunks live there and high stays free.
   - The bounce gets 5 to 20 rounds a second, and 1 to 5 in the worst views.

7. ~~Chunks joined by portals~~: not needed, see 6.
8. **Then the game.** Plan it after 6.
