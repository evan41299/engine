// Blob shadows (Illumination "Blob Shadows"): each moving object is an ellipsoid; a pixel is shaded by
// one when the ray from it towards the (mostly overhead) light passes through it. Being per pixel,
// blobs land on stairs, slopes and ledges, stretch a little at low sun and fade the farther below
// their caster a surface is. Overlapping blobs don't stack (the darkest wins).
#define BLOB_MAX 32
uniform int blobCount;
uniform vec4 blobCenter[BLOB_MAX]; // centre
uniform vec4 blobSize[BLOB_MAX];   // radii, bottom y
uniform vec4 blobParams;           // opacity (sun fade in), softness, ambient share, -
uniform vec3 blobDir;              // towards the light the blobs use

// How shaded `p` is by blobs, 0 (none) .. opacity.
float blobShade(vec3 p) {
    float shade = 0.0;
    for (int i = 0; i < BLOB_MAX; ++i) {
        if (i >= blobCount) break;
        vec3 r = blobSize[i].xyz;
        float bottom = blobSize[i].w;
        float lift = r.y * 0.3;                  // only what's under it: an object doesn't shade its own legs...
        if (p.y > bottom + lift) continue;
        vec3 q = (p - blobCenter[i].xyz) / r;    // the ellipsoid is a unit sphere here
        vec3 d = normalize(blobDir / r);
        float along = -dot(q, d);                // the ray p + d*s passes closest to the centre at s = along
        if (along <= 0.0) continue;              // the blob is behind the ray
        float miss = length(q + d * along);      // in radii: < 1 goes through it
        float core = 1.0 - smoothstep(1.0 - blobParams.y, 1.0 + blobParams.y, miss);
        float below = bottom - p.y;              // meters under the caster's bottom
        float reach = max(r.y * 4.0, 1.0);       // fades out by about two caster heights down
        float fade = (1.0 - smoothstep(reach * 0.25, reach, below)) * smoothstep(lift, 0.0, -below); // ...with no hard line on them
        shade = max(shade, core * fade);
    }
    return shade * blobParams.x;
}
