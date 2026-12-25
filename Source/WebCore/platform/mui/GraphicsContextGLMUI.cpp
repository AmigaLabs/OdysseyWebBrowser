/*
 * GL is not available on the MUI port; accelerated compositing is forced off in WebView.
 */

#include "config.h"
#include "GraphicsContextGLMUI.h"

#if ENABLE(WEBGL)

#include "ANGLEHeaders.h"
#include "ANGLEUtilities.h"
#include "GraphicsContextCairo.h"
#include "GraphicsLayerContentsDisplayDelegate.h"
#include "ImageBuffer.h"
#include "PixelBuffer.h"
#include <cairo.h>
#include <wtf/MainThread.h>

#if ENABLE(VIDEO)
#include "VideoFrame.h"
#endif

extern "C" void angleMesaReverseRows(int);

namespace WebCore {

static EGLDisplay sharedDisplay()
{
    static bool tried;
    static EGLDisplay shared = EGL_NO_DISPLAY;

    if (tried)
        return shared;
    tried = true;

    const EGLint attributes[] = { EGL_PLATFORM_ANGLE_TYPE_ANGLE, EGL_PLATFORM_ANGLE_TYPE_OPENGLES_ANGLE, EGL_NONE };
    auto display = EGL_GetPlatformDisplayEXT(EGL_PLATFORM_ANGLE_ANGLE, reinterpret_cast<void*>(EGL_DEFAULT_DISPLAY), attributes);
    if (display != EGL_NO_DISPLAY && EGL_Initialize(display, nullptr, nullptr))
        shared = display;
    return shared;
}

GraphicsContextGLANGLE::~GraphicsContextGLANGLE()
{
    if (!m_contextObj || !makeContextCurrent())
        return;

    GL_Disable(DEBUG_OUTPUT);

    // What is not there has the name 0, which is ignored
    const GLuint textures[] = { m_texture, m_preserveDrawingBufferTexture };
    const GLuint renderbuffers[] = { m_multisampleColorBuffer, m_multisampleDepthStencilBuffer, m_depthStencilBuffer };
    const GLuint framebuffers[] = { m_multisampleFBO, m_preserveDrawingBufferFBO, m_fbo };
    GL_DeleteTextures(std::size(textures), textures);
    GL_DeleteRenderbuffers(std::size(renderbuffers), renderbuffers);
    GL_DeleteFramebuffers(std::size(framebuffers), framebuffers);

    EGL_MakeCurrent(m_displayObj, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    EGL_DestroyContext(m_displayObj, m_contextObj);
}

bool GraphicsContextGLANGLE::makeContextCurrent()
{
    if (EGL_GetCurrentContext() == m_contextObj)
        return true;
    return EGL_MakeCurrent(m_displayObj, EGL_NO_SURFACE, EGL_NO_SURFACE, m_contextObj);
}

void GraphicsContextGLANGLE::checkGPUStatus()
{
}

void GraphicsContextGLANGLE::platformReleaseThreadResources()
{
}

RefPtr<GraphicsContextGL> createWebProcessGraphicsContextGL(const GraphicsContextGLAttributes& attributes)
{
    // Mesa's context belongs to one thread
    if (!isMainThread())
        return nullptr;
    return GraphicsContextGLMUI::create(GraphicsContextGLAttributes { attributes });
}

RefPtr<GraphicsContextGLMUI> GraphicsContextGLMUI::create(GraphicsContextGLAttributes&& attributes)
{
    auto context = adoptRef(*new GraphicsContextGLMUI(WTFMove(attributes)));
    if (!context->initialize())
        return nullptr;
    return context;
}

GraphicsContextGLMUI::GraphicsContextGLMUI(GraphicsContextGLAttributes&& attributes)
    : GraphicsContextGLANGLE(WTFMove(attributes))
{
}

GraphicsContextGLMUI::~GraphicsContextGLMUI()
{
    if (!m_contextObj || !makeContextCurrent())
        return;
    GL_DeleteTextures(1, &m_displayTexture);
    GL_DeleteFramebuffers(1, &m_displayFBO);
}

RefPtr<GraphicsLayerContentsDisplayDelegate> GraphicsContextGLMUI::layerContentsDisplayDelegate()
{
    return nullptr;
}

#if ENABLE(VIDEO)
bool GraphicsContextGLMUI::copyTextureFromVideoFrame(VideoFrame&, PlatformGLObject, GCGLenum, GCGLint, GCGLenum, GCGLenum, GCGLenum, bool, bool)
{
    return false; // the caller paints the frame and uploads it
}
#endif

#if ENABLE(MEDIA_STREAM) || ENABLE(WEB_CODECS)
RefPtr<VideoFrame> GraphicsContextGLMUI::surfaceBufferToVideoFrame(SurfaceBuffer)
{
    return nullptr;
}
#endif

bool GraphicsContextGLMUI::platformInitializeContext()
{
    m_isForWebGL2 = contextAttributes().isWebGL2;

    auto display = sharedDisplay();
    if (display == EGL_NO_DISPLAY)
        return false;
    m_displayObj = display;

    const EGLint configAttributes[] = {
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_SURFACE_TYPE, 0,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_NONE
    };
    EGLint count = 0;
    EGL_ChooseConfig(display, configAttributes, &m_configObj, 1, &count);
    if (count != 1)
        return false;

    EGL_BindAPI(EGL_OPENGL_ES_API);

    Vector<EGLint> attributes { EGL_CONTEXT_CLIENT_VERSION, m_isForWebGL2 ? 3 : 2 };
    if (!m_isForWebGL2) {
        // ANGLE would make it an ES 3 context
        attributes.appendList({ EGL_CONTEXT_OPENGL_BACKWARDS_COMPATIBLE_ANGLE, EGL_FALSE });
    }
    attributes.appendList({
        EGL_CONTEXT_WEBGL_COMPATIBILITY_ANGLE, EGL_TRUE,
        EGL_ROBUST_RESOURCE_INITIALIZATION_ANGLE, EGL_TRUE,
        EGL_CONTEXT_CLIENT_ARRAYS_ENABLED_ANGLE, EGL_FALSE,
        EGL_CONTEXT_BIND_GENERATES_RESOURCE_CHROMIUM, EGL_FALSE,
        EGL_NONE
    });

    m_contextObj = EGL_CreateContext(display, m_configObj, EGL_NO_CONTEXT, attributes.data());
    return m_contextObj != EGL_NO_CONTEXT && makeContextCurrent();
}

bool GraphicsContextGLMUI::platformInitialize()
{
    GL_GenTextures(1, &m_displayTexture);
    GL_BindTexture(GL_TEXTURE_2D, m_displayTexture);
    GL_TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    GL_TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    GL_TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    GL_TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    GL_BindTexture(GL_TEXTURE_2D, 0);
    GL_GenFramebuffers(1, &m_displayFBO);

    m_canReadBGRA = supportsExtension("GL_EXT_read_format_bgra"_s);
    if (m_canReadBGRA)
        ensureExtensionEnabled("GL_EXT_read_format_bgra"_s);
    return true;
}

bool GraphicsContextGLMUI::reshapeDrawingBuffer()
{
    const auto size = getInternalFramebufferSize();
    GLuint format = contextAttributes().alpha ? GL_RGBA : GL_RGB;
    auto [target, binding] = drawingBufferTextureBindingPoint();
    ScopedRestoreTextureBinding restoreBinding(binding, target, target != TEXTURE_RECTANGLE_ARB);

    for (auto texture : { m_displayTexture, m_texture }) {
        GL_BindTexture(target, texture);
        GL_TexImage2D(target, 0, format, size.width(), size.height(), 0, format, GL_UNSIGNED_BYTE, nullptr);
    }
    return true;
}

void GraphicsContextGLMUI::prepareForDisplay()
{
    if (!makeContextCurrent())
        return;

    prepareTexture();
    std::swap(m_texture, m_displayTexture);

    if (m_preserveDrawingBufferTexture) {
        // Drawing goes on in m_preserveDrawingBufferTexture, m_texture is only the target of the next copy
        GL_BindFramebuffer(GL_FRAMEBUFFER, m_preserveDrawingBufferFBO);
        GL_FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_texture, 0);
    } else {
        GL_BindFramebuffer(GL_FRAMEBUFFER, m_fbo);
        GL_FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_texture, 0);
    }

    GL_BindFramebuffer(GL_FRAMEBUFFER, m_state.boundDrawFBO);
    if (m_isForWebGL2 && m_state.boundReadFBO != m_state.boundDrawFBO)
        GL_BindFramebuffer(GL_READ_FRAMEBUFFER, m_state.boundReadFBO);
}

template<typename Function>
void GraphicsContextGLMUI::readDisplayTexture(const Function& read)
{
    GL_BindFramebuffer(GL_FRAMEBUFFER, m_displayFBO);
    GL_FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_displayTexture, 0);
    read();
    GL_FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);

    GL_BindFramebuffer(GL_FRAMEBUFFER, m_state.boundDrawFBO);
    if (m_isForWebGL2 && m_state.boundReadFBO != m_state.boundDrawFBO)
        GL_BindFramebuffer(GL_READ_FRAMEBUFFER, m_state.boundReadFBO);
}

static void premultiplyRow(uint32_t* row, unsigned width)
{
    for (unsigned x = 0; x < width; x++) {
        uint32_t p = row[x], a = p >> 24;
        if (a != 255)
            row[x] = a << 24 | (p >> 16 & 0xff) * a / 255 << 16 | (p >> 8 & 0xff) * a / 255 << 8 | (p & 0xff) * a / 255;
    }
}

// GL's RGBA to Cairo's ARGB32
static void copyRow(uint32_t* __restrict to, const uint32_t* __restrict from, unsigned width, bool premultiply)
{
    if (!premultiply) {
        for (unsigned x = 0; x < width; x++) {
            uint32_t p = from[x];
            to[x] = (p & 0xff00ff00) | (p & 0xff) << 16 | (p >> 16 & 0xff);
        }
        return;
    }
    for (unsigned x = 0; x < width; x++) {
        uint32_t p = from[x], a = p >> 24;
        to[x] = a << 24 | (p & 0xff) * a / 255 << 16 | (p >> 8 & 0xff) * a / 255 << 8 | (p >> 16 & 0xff) * a / 255;
    }
}

void GraphicsContextGLMUI::drawSurfaceBufferToImageBuffer(SurfaceBuffer source, ImageBuffer& imageBuffer)
{
    // Straight into the canvas's own surface, if it has the same size
    const auto size = getInternalFramebufferSize();
    auto* platformContext = imageBuffer.context().platformContext();
    auto* surface = platformContext ? cairo_get_target(platformContext->cr()) : nullptr;
    if (size.isEmpty() || !surface || cairo_surface_get_type(surface) != CAIRO_SURFACE_TYPE_IMAGE
        || cairo_image_surface_get_format(surface) != CAIRO_FORMAT_ARGB32
        || cairo_image_surface_get_width(surface) != size.width() || cairo_image_surface_get_height(surface) != size.height()) {
        GraphicsContextGLANGLE::drawSurfaceBufferToImageBuffer(source, imageBuffer);
        return;
    }

    if (!makeContextCurrent())
        return;

    const int stride = cairo_image_surface_get_stride(surface);
    if (source == SurfaceBuffer::DisplayBuffer && m_canReadBGRA && stride == size.width() * 4) {
        // The GPU turns red and blue round, and Mesa the rows: nothing is left to do here
        cairo_surface_flush(surface);
        auto* to = cairo_image_surface_get_data(surface);
        readDisplayTexture([&] {
            ScopedBufferBinding scopedPixelPackBufferReset(GL_PIXEL_PACK_BUFFER, 0, m_isForWebGL2);
            setPackParameters(1, 0, false);
            angleMesaReverseRows(1);
            GL_ReadnPixelsRobustANGLE(0, 0, size.width(), size.height(), GL_BGRA_EXT, GL_UNSIGNED_BYTE, stride * size.height(), nullptr, nullptr, nullptr, to);
            angleMesaReverseRows(0);
        });
        if (!contextAttributes().premultipliedAlpha) {
            for (int y = 0; y < size.height(); y++)
                premultiplyRow(reinterpret_cast<uint32_t*>(to + y * stride), size.width());
        }
        cairo_surface_mark_dirty(surface);
        return;
    }

    RefPtr pixels = source == SurfaceBuffer::DrawingBuffer ? readRenderingResults() : readCompositedResults();
    if (!pixels)
        return;

    cairo_surface_flush(surface);
    auto* to = cairo_image_surface_get_data(surface);
    auto* from = reinterpret_cast<const uint32_t*>(pixels->bytes().data());
    // GL's first row is the lowest one
    for (int y = 0; y < size.height(); y++)
        copyRow(reinterpret_cast<uint32_t*>(to + y * stride), from + (size.height() - 1 - y) * size.width(), size.width(), !contextAttributes().premultipliedAlpha);
    cairo_surface_mark_dirty(surface);
}

RefPtr<PixelBuffer> GraphicsContextGLMUI::readCompositedResults()
{
    RefPtr<PixelBuffer> result;
    readDisplayTexture([&] {
        result = readPixelsForPaintResults();
    });
    return result;
}

#if ENABLE(WEBXR)
bool GraphicsContextGLMUI::addFoveation(IntSize, IntSize, IntSize, std::span<const GCGLfloat>, std::span<const GCGLfloat>, std::span<const GCGLfloat>)
{
    return false;
}

void GraphicsContextGLMUI::enableFoveation(GCGLuint)
{
}

void GraphicsContextGLMUI::disableFoveation()
{
}
#endif

} // namespace WebCore

#endif // ENABLE(WEBGL)
