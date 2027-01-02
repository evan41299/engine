# Rules for the shader templates that a software GL (the tests' llvmpipe) can't catch.
# lit.fs must not discard before the material runs: most GPUs stop discarded pixels, leaving their 2x2 neighbours'
# derivatives (bump normals, texture mips) undefined: the LOD dither's kept half shaded black there.
file(READ "${ROOT}/content/shaders/lit.fs" lit)
if(lit MATCHES "lodDither\\(\\)")
    message(FATAL_ERROR "lit.fs calls lodDither() (an early discard): use lodDithered() and discard after the material")
endif()
