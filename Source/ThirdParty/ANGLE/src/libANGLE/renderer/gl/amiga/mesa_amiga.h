//
// mesa_amiga.h: the one OpenGL ES context ANGLE draws with on ARiAOS4, from mesa.library.
// Plain C with none of the system's names in it, for the sake of ANGLE's C++.
//

#ifndef LIBANGLE_RENDERER_GL_AMIGA_MESA_AMIGA_H_
#define LIBANGLE_RENDERER_GL_AMIGA_MESA_AMIGA_H_

#ifdef __cplusplus
extern "C" {
#endif

// Opens the library, makes the context and makes it current for the calling thread; 0 if it can't.
// Another open gives the same context.
int angleMesaOpen(void);
void angleMesaClose(void);
// 1 if the calling thread is the one the context is current for
int angleMesaIsOwner(void);
void *angleMesaGetProcAddress(const char *name);
// glReadPixels starts with the highest row while on; ANGLE does not know, so back off right after
void angleMesaReverseRows(int on);

#ifdef __cplusplus
}
#endif

#endif  // LIBANGLE_RENDERER_GL_AMIGA_MESA_AMIGA_H_
