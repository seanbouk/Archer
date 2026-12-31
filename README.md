# Archer

A Saturn homebrew set in a cave system, lit by exactly one light: the flaming arrow in your bow. You carry it as a torch until you shoot it, then watch its light streak away until it hits something and goes out, and light another.

It builds on the baked bounce lighting from *A Christmas Carol* (seanbouk/Christmas-Carol, `docs/lighting/`), but darkens each quad towards true black through the VDP2/palette instead of VDP1 gouraud, with a fully dynamic light.

There's no game yet, only spikes. Start with [docs/design.md](docs/design.md): the plan, the answers to the open questions, and the spike order.

## The Saturn test disc

`saturn/boot` proves the toolchain, and the darkening scheme on the real chips. It needs the SH-2 GCC and libyaul in WSL, set up as in Christmas Carol's README.

    python tools/boot/make_data.py private/sim/textures.json saturn/boot/gen
    wsl -d Ubuntu-24.04 -- bash saturn/build.sh boot

The cave (`saturn/cave`) is made from a text file of nodes and tunnels, and its walk test checks you can always get out:

    python tools/cave/make_cave.py levels/first.txt private/sim/textures.json saturn/cave
    blender -b art/arms.blend -P tools/arms/export_arms.py
    wsl -d Ubuntu-24.04 -- bash saturn/build.sh cave
    wsl -d Ubuntu-24.04 -- bash tools/cave/walk_test.sh

- **Emulator:** double-click `TEST.bat` in the root (Mednafen). Every build rewrites it to run the disc just built. Each disc also gets its own: `TEST-tunnel.bat`, `TEST-water.bat`, `TEST-cave.bat`. For an Xbox controller, plug it in, close Mednafen and run `python tools/xbox_pad.py` once.
- **Real Saturn:** `build/saturn/sat/boot-<date>-<time>.bin` and `.cue` on the Satiator. Every build gets a new name, so the Saturn can't load an old one from a cache.
- **What you should see:** PASS; one texture at 32 brightnesses, fading evenly to near black; a strip going from black to full orange; and a tunnel, unrolled flat, with an arrow's light sweeping along it and no missing blocks. A holds the arrow, left and right move it, B puts it out.

`saturn/bench.sh <program> <tag> [-D...]` builds a test copy, boots it headless and saves `build/bench/<tag>.png`. Several can run at once.

## The tunnel on the Saturn

`saturn/tunnel` is spike 4: the darkening simulator's tunnel in 3D on the Saturn, to see how many quads fit.

    python tools/tunnel/make_data.py private/sim/textures.json saturn/tunnel/gen
    wsl -d Ubuntu-24.04 -- bash saturn/build.sh tunnel

- **Pad:** up and down walk, left and right turn, A or C shoot, B changes how finely near quads are split (0-3), X paints true black blue, START hides the text.
- **Y runs the survey:** about 25 seconds stepping through the whole tunnel, then a table of average and worst times.
- Test build flags are listed at the top of `main.c`.

## The flooded room on the Saturn

`saturn/water` is spike 5: a cave with a pillar standing in water that reflects it, and four ways of darkening the rock to compare.

    python tools/water/make_data.py private/sim/textures.json saturn/water/gen
    wsl -d Ubuntu-24.04 -- bash saturn/build.sh water

- **Pad:** up and down walk, left and right turn, L and R look up and down, A or C shoot, B goes round the darkening methods (shared, 31 palettes, 55 palettes, gouraud through the palettes), X takes the water away, Z changes the detail, Y runs the survey, START hides the text.

`saturn/benches.sh <program> <sheet> "tag -DFLAG" ...` runs several benches at once and joins the shots into one picture.

## The darkening simulator

`tools/sim` is a PC mock-up of the lighting at 320×224: a cave tunnel lit by the arrow, comparing ways of darkening quads towards black. It settled the scheme in `docs/design.md` §1.

    python tools/sim/make_textures.py private/pbr/raw private/sim/textures.json
    python tools/sim/build_sim.py private/sim/textures.json private/sim/index.html

The PBR sets (Poly Haven, CC0: cliff_side, rock_ground, dark_rock, plus rock_face and rock_wall_08) go in git-ignored `private/pbr/raw/<name>/`, from `https://dl.polyhaven.org/file/ph-assets/Textures/png/1k/<name>/<name>_{diff,nor_gl,rough,disp}_1k.png`.

## The faux normal map test (dropped)

It works, but at 64 × 64 texels it doesn't show enough to be worth the memory (`docs/design.md` §2). Kept for reference.

`tools/normals` turns the same PBR sets into Saturn textures that react to the light's direction (`docs/design.md` §2), and saves a picture of every step. The page it writes spins an asteroid, cylinder or cube with two methods side by side, and adds up the memory.

    python tools/normals/pipeline.py private/pbr/raw private/normals

Then open `private/normals/index.html`. The knobs are in `RECIPE` and `SETS` at the top of `pipeline.py`; `private/normals/ram.md` has the measured sizes.

**The geometry route** replaces that pipeline's lighting, which exaggerated contrast. It shapes a real plane from the normal map, renders it from 41 angles in Blender, and squares each view up. Per rock (`D=private/normals/<rock>/plane`):

    python tools/normals/relief.py private/pbr/raw <rock> $D
    blender -b -P tools/normals/render_plane.py -- $D 0 1
    python tools/normals/square.py $D
    python tools/normals/plane_page.py private/normals

Then open `private/normals/plane.html`. To put every rock's views on the spinning asteroid (after `pipeline.py`, which supplies the old methods to compare with), run this and open `private/normals/index.html`:

    python tools/normals/pack.py private/normals

`$D/plane.blend` is the scene. `$D/views/*.npy` are large and can be deleted afterwards.
