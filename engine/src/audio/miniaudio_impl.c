/* Single translation unit for the C audio libraries. Compiled as C: faster, and isolated from the
   PCH and C++ warnings. stb_vorbis gives miniaudio OGG Vorbis; qoa.h (raylib's) decodes QOA. */
#define STB_VORBIS_HEADER_ONLY
#include <extras/stb_vorbis.c>
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>
#undef STB_VORBIS_HEADER_ONLY
#include <extras/stb_vorbis.c>

#define QOA_IMPLEMENTATION
#define QOA_NO_STDIO
#include ENGINE_QOA_H

short* eng_qoa_decode(const unsigned char* bytes, int size, unsigned* channels, unsigned* rate, unsigned* frames) {
    qoa_desc d;
    short* pcm = qoa_decode(bytes, size, &d);
    if (pcm) {
        *channels = d.channels;
        *rate = d.samplerate;
        *frames = d.samples;
    }
    return pcm;
}

void eng_qoa_free(short* pcm) { QOA_FREE(pcm); }
