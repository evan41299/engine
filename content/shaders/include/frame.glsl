// Per-frame data every lit shader shares: one uniform block the renderer uploads once per view
// (MaterialLibrary, engine/render/FrameBlock.hpp mirrors it member for member, std140), not each
// program's own copy. Change both together.
#define MAX_POINT_LIGHTS 16
#define BLOB_MAX 32
layout(std140, binding = 0) uniform Frame {
    mat4 viewProj;          // world -> clip, the 3D pass's camera
    mat4 shadowMatrix[5];   // world -> cascade clip space (depth bias baked in); [shadowCount] = far map
    vec3 viewPos;       float time;
    vec3 viewForward;   float exposure;
    vec3 lightDir;      float fogDensity;   // direction light travels (normalized); fog 0 = off
    vec3 lightColor;    int hdrOutput;      // linear, intensity baked in; 1: a post chain tonemaps, so output linear HDR
    vec3 ambientSky;    int viewMode;       // linear; the editor's View Mode (debugview.glsl)
    vec3 ambientGround; int shadowCount;    // linear; 0 = unshadowed
    vec3 fogColor;      int pointLightCount;
    vec3 blobDir;       int blobCount;      // towards the light the blobs use
    vec4 blobParams;    // opacity (sun fade in), softness, ambient share, -
    vec4 shadowSplits;  // view depth where each cascade ends
    vec4 shadowTexels;  // world size of one texel, per cascade
    vec4 shadowParams;  // x cascade blend, y normal bias (texels), z filter radius (texels), w strength
    vec4 shadowFar;     // far map: x on, y fade-out start, z texel size, w fade-out end (view depth)
    vec4 shadowAtlas[5];                    // tile offset.xy, size.zw within the atlas (0..1)
    vec4 pointLightPos[MAX_POINT_LIGHTS];   // xyz, radius of the glowing object
    vec4 pointLightColor[MAX_POINT_LIGHTS]; // linear rgb x intensity, range
    vec4 pointLightSpot[MAX_POINT_LIGHTS];  // spot direction, cos of the outer half-angle (-1: a point light)
    vec4 pointLightFn[MAX_POINT_LIGHTS];    // cos inner, light function pattern (0 none) + intensity * 0.9, its scale, speed
    vec4 blobCenter[BLOB_MAX];              // centre
    vec4 blobSize[BLOB_MAX];                // radii, bottom y
    vec4 cloudShadowArea;   // the cloud shadow map: world xz of its corner, size (0: none), the plane's height
    vec4 cloudShadowParams; // strength, light let through off the map (a low sun's rays land beyond it), -, -
    vec4 weather;           // wetness 0..1, rain 0..1, -, -
    vec4 shelterArea;       // the shelter map: world xz of its corner, size (0: none), -
    vec4 rainDir;           // the way the rain falls (normalized: wind and gravity), wind speed (m/s)
    vec4 snow;              // snowfall 0..1, snow cover 0..1, snow depth (m), on walls (0..1, heaviest facing the wind)
    vec4 snowStyle;         // shading (0 faceted, 1 smooth, 2 pixel bands), bands, patch scale, patch edge
    vec4 snowSide;          // Side Snow Intensity (0..1: how solid its patches are), -, -, -
    vec4 trample;           // packed snow (tracks): linear colour, edge width (m)
    vec4 trampleParams;     // x 1: dithered edge (0 smooth), y how much painted snow thins where trampled, -, -
    vec4 interactionArea;   // the interaction map (include/interaction.glsl): texel (m, 0: none), corner (world texels), resolution
    vec4 interactionChannels; // which hold data: x snow, y water; z the ripples' look (normal strength)
    vec4 retro;             // Retro Precision (include/retro.glsl): vertex snap (px tall), world snap (m), affine textures, aspect
};
