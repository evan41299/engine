#version 450
// Occlusion culling: the scene's depth shrunk to a few hundred texels, each the farthest depth under it (so a box
// nearer than that everywhere it covers is in front of something, and one farther than that is hidden behind it).
uniform sampler2D depthTexture; // the scene's depth (0 near .. 1 far)
uniform ivec2 sourceSize;
uniform ivec2 targetSize;
out vec4 finalColor;

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    ivec2 lo = p * sourceSize / targetSize;
    ivec2 hi = min(((p + 1) * sourceSize + targetSize - 1) / targetSize, sourceSize);
    float farthest = 0.0;
    for (int y = lo.y; y < hi.y; ++y)
        for (int x = lo.x; x < hi.x; ++x) farthest = max(farthest, texelFetch(depthTexture, ivec2(x, y), 0).r);
    finalColor = vec4(farthest, 0.0, 0.0, 1.0);
}
