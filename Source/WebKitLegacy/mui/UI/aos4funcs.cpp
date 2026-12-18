#include <stdio.h>
#include <proto/exec.h>
#include <proto/intuition.h>
#include <proto/graphics.h>
#include <stdarg.h>

/* A cairo ARGB32 pixel is a native-endian 32-bit word: A R G B bytes on
   big-endian AmigaOS 4, B G R A bytes on little-endian ARiAOS4 (ARM). */
#if defined(__ARIAOS4__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define PIXF_NATIVE_ARGB PIXF_B8G8R8A8
#else
#define PIXF_NATIVE_ARGB PIXF_A8R8G8B8
#endif

#ifdef __cplusplus
extern "C" {
#endif


// int stccpy(char *p, const char *q, int n)
// {
//    char *t = p;
//    while ((*p++ = *q++) && --n > 0);
//    p[-1] = '\0';
//    return p - t;
// }


Object * STDARGS VARARGS68K DoSuperNew(struct IClass *cl, Object * obj, ...)
{
        Object *rc;
        va_list args;
        struct opSet msg;

        va_start(args, obj);
        msg.MethodID = OM_NEW;
#if defined(__arm__)
        /* ARM varargs are not laid out as a tag list: copy the pairs up to
           TAG_DONE (and a TAG_MORE's pointer) into one. */
        struct TagItem tags[128];
        int n = 0;
        for (;;) {
            Tag t = va_arg(args, Tag);
            tags[n].ti_Tag = t;
            if (t == TAG_DONE || n == 127) { tags[n].ti_Tag = TAG_DONE; tags[n].ti_Data = 0; break; }
            tags[n].ti_Data = va_arg(args, ULONG);
            if (t == TAG_MORE) break;
            n++;
        }
        msg.ops_AttrList = tags;
#else
        msg.ops_AttrList = va_getlinearva(args, struct TagItem *);
#endif
        msg.ops_GInfo = NULL;
        rc = (Object *)DoSuperMethodA(cl, obj, (Msg)&msg);
        va_end(args);

        return rc;
}

#define AllocVecShared(size, flags)  AllocVecTags((size), AVT_Type, MEMF_SHARED, AVT_Lock, FALSE, ((flags)&MEMF_CLEAR) ? AVT_ClearWithValue : TAG_IGNORE, 0, TAG_DONE)

static LONG do_alpha(LONG a, LONG v)
{
  LONG tmp  = (a*v);
  return ((tmp<<8) + tmp + 32768)>>16;
}

ULONG _WritePixelArrayAlpha(APTR src, UWORD srcx, UWORD srcy, UWORD srcmod, struct RastPort *rp, UWORD destx, UWORD desty, UWORD width, UWORD height, ULONG globalalpha)
{
  ULONG pixels = 0;

  if(width > 0 && height > 0)
  {
    ULONG *buf;

    if((buf = (ULONG *)AllocVecShared(width * 4, MEMF_ANY)) != NULL)
    {
      ULONG x, y;

      // Incorrect but cant bother with alpha channel math for now
      globalalpha = 255 - (globalalpha >> 24);

      for(y = 0; y < height; y++)
      {
        ULONG *spix;
        ULONG *dpix;

        //ReadPixelArray(buf, 0, 0, width * 4, rp, destx, desty + y, width, 1, RECTFMT_ARGB);
        ReadPixelArray(rp, destx, desty + y, (uint8 *)buf, 0, 0, width * 4, PIXF_NATIVE_ARGB, width, 1);


        spix = (ULONG *)((ULONG)src + (srcy + y) * srcmod + srcx * sizeof(ULONG));
        dpix = buf;

        for(x = 0; x < width; x++)
        {
          ULONG srcpix, dstpix, a, r, g, b;

          srcpix = *spix++;
          dstpix = *dpix;

          a = (srcpix >> 24) & 0xff;
          r = (srcpix >> 16) & 0xff;
          g = (srcpix >> 8) & 0xff;
          b = (srcpix >> 0) & 0xff;

          a = a - globalalpha;

          if(a > 0)
          {
            ULONG dest_r, dest_g, dest_b;

            dest_r = (dstpix >> 16) & 0xff;
            dest_g = (dstpix >> 8) & 0xff;
            dest_b = (dstpix >> 0) & 0xff;

            dest_r += do_alpha(a, r - dest_r);
            dest_g += do_alpha(a, g - dest_g);
            dest_b += do_alpha(a, b - dest_b);

            dstpix = 0xff000000 | dest_r << 16 | dest_g << 8 | dest_b;
          }

          *dpix++ = dstpix;
          pixels++;
        }

        //WritePixelArray(buf, 0, 0, width * 4, rp, destx, desty + y, width, 1, RECTFMT_ARGB);
        WritePixelArray((uint8 *)buf,0,0,width *4, PIXF_NATIVE_ARGB,rp,destx, desty + y, width, 1);
      }

      FreeVec(buf);
    }
  }

  return pixels;
}


APTR ARGB2BGRA(APTR src, uint32_t stride, uint32_t height)
{
    APTR _return = malloc(stride * height);
    uint32_t * dstptr = (uint32_t *)_return;
    uint32_t * srcptr = (uint32_t *)src;
    uint32_t x, y, pixelsperline = stride / 4, srcval, dstval;

    for (y = 0; y < height; y++)
        for (x = 0; x < pixelsperline; x++)
        {
            srcval = (*srcptr);
            dstval = 0;
            dstval |= ((srcval & 0x000000FF) >> 0)  << 24;
            dstval |= ((srcval & 0x0000FF00) >> 8)  << 16;
            dstval |= ((srcval & 0x00FF0000) >> 16) << 8;
            dstval |= ((srcval & 0xFF000000) >> 24) << 0;

            (*dstptr) = dstval;
            srcptr++;
            dstptr++;
        }

    return _return;
}

VOID ARGB2BGRAFREE(APTR dst)
{
    if (dst)
        free(dst);
}

#ifdef __cplusplus
}
#endif

