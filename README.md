# Archer

A Saturn homebrew set in a cave system, lit by exactly one light: the flaming arrow in your bow. You carry it as a torch until you shoot it, then watch its light streak away until it hits something and goes out, and light another.

It builds on the baked bounce lighting from *A Christmas Carol* (seanbouk/Christmas-Carol, `docs/lighting/`), but darkens each quad towards true black through the VDP2/palette instead of VDP1 gouraud, with a fully dynamic light.

Nothing is built yet. Start with [docs/design.md](docs/design.md): the plan, the answers to the open questions, and the spike order.

## The darkening simulator

`tools/sim` is a PC mock-up of the lighting at 320×224: a cave tunnel lit by the arrow, comparing ways of darkening quads towards black. It settled the scheme in `docs/design.md` §1.

    python tools/sim/make_textures.py private/pbr/raw private/sim/textures.json
    python tools/sim/build_sim.py private/sim/textures.json private/sim/index.html

The PBR sets (Poly Haven, CC0: cliff_side, rock_ground, dark_rock, plus rock_face and rock_wall_08) go in git-ignored `private/pbr/raw/<name>/`, from `https://dl.polyhaven.org/file/ph-assets/Textures/png/1k/<name>/<name>_{diff,nor_gl,rough,disp}_1k.png`.
