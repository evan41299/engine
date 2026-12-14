# Engine Swag libraries

`lib/` holds libraries every project's scripts can use: `include "transform"` or
`import transform`. A file with the same name in a project's `scripts/lib/` takes precedence.
Ctrl+click a name in the code editor to jump to where it's defined, here included.

Libraries are pure Swag: they can't name devices (`world`, `hud`...), so they take entities as
parameters. Anything that needs the engine is a built-in device function instead (see the main README).

- `transform.swag`: `vec3`; an entity's `position/forward/right/up/back/left/velocity`
  (`me.forward` works once included); `plus minus times dot cross length distance normalize flat mix`;
  local <-> world (`toWorld`, `toLocal`, `toWorldDir`, `toLocalDir`); `relativeTo(camera, x, z)`.
- `tween.swag`: easing curves (`ease("bounce", t)`, `easeOutBack`...), `approach`, `damp`, `dampv`,
  `dampAngle`, `wrapAngle`; `Timer(seconds)` with `finished/progress/restart`;
  `Cooldown(seconds)` with `cool/ready/use`.
- `state.swag`: `machine("idle")`, `go`, `enter` (true once after a change), `advance`, `timeIn`, `goBack`.
- `random.swag`: `chance(p)`, `spread`, `insideCircle/onCircle/insideSphere/onSphere`, `pickIndex(weights)`.
