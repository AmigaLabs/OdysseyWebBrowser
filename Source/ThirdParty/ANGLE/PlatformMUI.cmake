# ARiAOS4: OpenGL ES from mesa.library (src/libANGLE/renderer/gl/amiga)
list(APPEND ANGLE_DEFINITIONS EGL_NO_PLATFORM_SPECIFIC_TYPES USE_SYSTEM_EGL)

list(APPEND ANGLE_SOURCES
    ${gl_backend_sources}

    src/common/system_utils_amiga.cpp

    ${libangle_gl_sources}

    ${libangle_gpu_info_util_sources}
    src/gpu_info_util/SystemInfo_amiga.cpp

    src/libANGLE/renderer/gl/amiga/DisplayAmiga.cpp
    src/libANGLE/renderer/gl/amiga/mesa_amiga.c
)

list(APPEND ANGLE_DEFINITIONS
    ANGLE_ENABLE_OPENGL
)
