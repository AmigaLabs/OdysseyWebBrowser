//
// mesa_amiga.c: the one OpenGL ES context ANGLE draws with on ARiAOS4, from mesa.library.
//

#undef __USE_INLINE__

#include <exec/exec.h>
#include <graphics/gfx.h>
#include <interfaces/mesa.h>
#include <mesa/mesa_defs.h>
#include <proto/exec.h>
#include <proto/graphics.h>

#include <stdlib.h>

#include "mesa_amiga.h"

static struct Library *sMesaBase;
static struct MesaIFace *sMesa;
static struct Library *sGfxBase;
static struct GraphicsIFace *sGfx;
static struct BitMap *sBitMap;
static MesaDrawable sDrawable;
static MesaContext sContext;
static struct Task *sOwner;
static int sCount;

static void closeAll(void)
{
    if (sMesa)
    {
        // The context belongs to the thread that made it
        if (sContext && sOwner == IExec->FindTask(NULL))
        {
            sMesa->MesaUnbindCurrent();
            sMesa->MesaDestroyContext(sContext);
            if (sDrawable)
                sMesa->MesaDestroyDrawable(sDrawable);
        }
        else if (sDrawable && !sContext)
            sMesa->MesaDestroyDrawable(sDrawable);
        IExec->DropInterface((struct Interface *)sMesa);
    }
    if (sMesaBase)
        IExec->CloseLibrary(sMesaBase);
    if (sBitMap)
        sGfx->FreeBitMap(sBitMap);
    if (sGfx)
        IExec->DropInterface((struct Interface *)sGfx);
    if (sGfxBase)
        IExec->CloseLibrary(sGfxBase);
    sContext  = NULL;
    sDrawable = NULL;
    sMesa     = NULL;
    sMesaBase = NULL;
    sBitMap   = NULL;
    sGfx      = NULL;
    sGfxBase  = NULL;
    sOwner    = NULL;
    sCount    = 0;
}

int angleMesaOpen(void)
{
    static const struct TagItem attributes[] = {{MESA_CONTEXT_API, MESA_API_GLES2},
                                                {MESA_CONTEXT_PROFILE, MESA_PROFILE_ES},
                                                {MESA_CONTEXT_MAJOR_VERSION, 3},
                                                {MESA_CONTEXT_MINOR_VERSION, 0},
                                                {TAG_DONE, 0}};
    static int atExit;

    if (sContext)
    {
        if (!angleMesaIsOwner())
            return 0;
        sCount++;
        return 1;
    }

    sMesaBase = IExec->OpenLibrary(MESA_LIBRARY_NAME, MESA_LIBRARY_VERSION);
    if (sMesaBase)
        sMesa = (struct MesaIFace *)IExec->GetInterface(sMesaBase, MESA_MAIN_INTERFACE_NAME,
                                                        MESA_MAIN_INTERFACE_VERSION, NULL);
    sGfxBase = IExec->OpenLibrary("graphics.library", 54);
    if (sGfxBase)
        sGfx = (struct GraphicsIFace *)IExec->GetInterface(sGfxBase, "main", 1, NULL);

    // Every picture is drawn into a framebuffer object: the drawable is there because a context needs one
    if (sMesa && sGfx)
        sBitMap = sGfx->AllocBitMapTags(16, 16, 32, BMATags_PixelFormat, PIXF_A8R8G8B8, TAG_DONE);

    if (!sBitMap || sMesa->MesaCreateBitmapDrawable(sBitMap, NULL, &sDrawable) != MESA_STATUS_OK ||
        sMesa->MesaCreateContext(sDrawable, attributes, &sContext) != MESA_STATUS_OK)
    {
        closeAll();
        return 0;
    }

    sOwner = IExec->FindTask(NULL);
    if (sMesa->MesaMakeCurrent(sContext, sDrawable, sDrawable) != MESA_STATUS_OK)
    {
        closeAll();
        return 0;
    }

    if (!atExit)
    {
        atExit = 1;
        atexit(closeAll);
    }
    sCount = 1;
    return 1;
}

void angleMesaClose(void)
{
    if (sCount > 0 && --sCount == 0)
        closeAll();
}

int angleMesaIsOwner(void)
{
    return sOwner && sOwner == IExec->FindTask(NULL);
}

void *angleMesaGetProcAddress(const char *name)
{
    return sMesa ? (void *)sMesa->MesaGetProcAddress(name) : NULL;
}

#define PACK_REVERSE_ROW_ORDER 0x93A4  // GL_ANGLE_pack_reverse_row_order

void angleMesaReverseRows(int on)
{
    if (sMesa != NULL)
        sMesa->glPixelStorei(PACK_REVERSE_ROW_ORDER, on != 0);
}
