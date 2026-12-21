// Flipbooks: an animation laid out as a grid of frames in one texture (left to right, top to bottom),
// for sprites and particles. For a material's fragment side.
//
//     vec2 uv = flipbookUV(i.uv, 4, 4, time * 12.0);   // a 4x4 sheet at 12 frames a second
//     vec4 c = texture(sheet, uv);
//
// `frame` may be any number: it wraps, and its fraction is ignored (flipbookBlend blends two frames).

vec2 flipbookCell(vec2 uv, int columns, int rows, float frame) {
    int cols = max(columns, 1), rws = max(rows, 1);
    int count = cols * rws;
    int f = int(mod(floor(frame), float(count)));
    vec2 cell = vec2(float(f % cols), float(f / cols));
    return (cell + clamp(uv, 0.0, 1.0)) / vec2(float(cols), float(rws));
}

vec2 flipbookUV(vec2 uv, int columns, int rows, float frame) { return flipbookCell(uv, columns, rows, frame); }

// Two neighbouring frames, blended by the fraction: smooth slow motion from few frames.
vec4 flipbookBlend(sampler2D sheet, vec2 uv, int columns, int rows, float frame) {
    vec4 a = texture(sheet, flipbookCell(uv, columns, rows, frame));
    vec4 b = texture(sheet, flipbookCell(uv, columns, rows, frame + 1.0));
    return mix(a, b, fract(frame));
}
