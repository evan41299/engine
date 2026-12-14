# Engine content

Files every project can use, addressed with the `engine:` prefix
(`engine:materials/MasterLit.material.glsl` = `content/materials/MasterLit.material.glsl`).
The player's `dist` target copies this folder next to the game.

- `shaders/lit.vs`, `shaders/lit.fs`: the lit template every material is compiled into
  (`#pragma material` in `lit.fs` is replaced by the material's code).
- `shaders/include/`: `surface.glsl` (the `Surface` a material fills in), `lighting.glsl`
  (GGX + hemisphere ambient), `noise.glsl` (value noise, fbm, cells, triplanar), `color.glsl`.
- `materials/MasterLit.material.glsl`: the procedural master material. Make instances
  (`.mat.json`) of it instead of copying it.
