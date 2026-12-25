/*
 * GL is not available on the MUI port; accelerated compositing is forced off in WebView.
 */

#pragma once

#if ENABLE(WEBGL)

#include "GraphicsContextGLANGLE.h"

namespace WebCore {

// WebGL through ANGLE and mesa.library. The page is painted by the processor, so the finished picture is
// kept in a texture of its own and read back when the canvas is painted.
class GraphicsContextGLMUI final : public GraphicsContextGLANGLE {
public:
    static RefPtr<GraphicsContextGLMUI> create(GraphicsContextGLAttributes&&);
    virtual ~GraphicsContextGLMUI();

    RefPtr<GraphicsLayerContentsDisplayDelegate> layerContentsDisplayDelegate() final;
#if ENABLE(VIDEO)
    bool copyTextureFromVideoFrame(VideoFrame&, PlatformGLObject texture, GCGLenum target, GCGLint level, GCGLenum internalFormat, GCGLenum format, GCGLenum type, bool premultiplyAlpha, bool flipY) final;
#endif
#if ENABLE(MEDIA_STREAM) || ENABLE(WEB_CODECS)
    RefPtr<VideoFrame> surfaceBufferToVideoFrame(SurfaceBuffer) final;
#endif
    void drawSurfaceBufferToImageBuffer(SurfaceBuffer, ImageBuffer&) final;
    RefPtr<PixelBuffer> readCompositedResults() final;
    bool reshapeDrawingBuffer() final;
    void prepareForDisplay() final;
#if ENABLE(WEBXR)
    bool addFoveation(IntSize, IntSize, IntSize, std::span<const GCGLfloat>, std::span<const GCGLfloat>, std::span<const GCGLfloat>) final;
    void enableFoveation(GCGLuint) final;
    void disableFoveation() final;
#endif

private:
    explicit GraphicsContextGLMUI(GraphicsContextGLAttributes&&);

    bool platformInitializeContext() final;
    bool platformInitialize() final;
    template<typename Function> void readDisplayTexture(const Function&);

    GCGLuint m_displayTexture { 0 };
    GCGLuint m_displayFBO { 0 };
    bool m_canReadBGRA { false };
};

} // namespace WebCore

#endif // ENABLE(WEBGL)
