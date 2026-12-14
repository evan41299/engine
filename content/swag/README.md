# Engine Swag libraries

`lib/` holds libraries every project's scripts can use: `include "transform"` or
`import transform`. A file with the same name in a project's `scripts/lib/` takes precedence.
Ctrl+click a name in the code editor to jump to where it's defined, here included.

- `transform.swag`: `vec3`, an entity's `position/forward/right/up/back/left/velocity`
  (`me.forward` works once included), vector math, local <-> world conversion and
  `relativeTo(camera, x, z)` for camera-relative movement.
