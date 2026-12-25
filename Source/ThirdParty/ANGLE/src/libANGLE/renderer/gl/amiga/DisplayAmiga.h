//
// DisplayAmiga.h: Defines the class interface for DisplayAmiga: OpenGL ES from mesa.library.
// All of ANGLE's contexts share one native context, drawn with on one thread.
//

#ifndef LIBANGLE_RENDERER_GL_AMIGA_DISPLAYAMIGA_H_
#define LIBANGLE_RENDERER_GL_AMIGA_DISPLAYAMIGA_H_

#include "libANGLE/renderer/gl/DisplayGL.h"

namespace rx
{

class DisplayAmiga : public DisplayGL
{
  public:
    DisplayAmiga(const egl::DisplayState &state);
    ~DisplayAmiga() override;

    egl::Error initialize(egl::Display *display) override;
    void terminate() override;
    egl::Error prepareForCall() override;

    SurfaceImpl *createWindowSurface(const egl::SurfaceState &state,
                                     EGLNativeWindowType window,
                                     const egl::AttributeMap &attribs) override;
    SurfaceImpl *createPbufferSurface(const egl::SurfaceState &state,
                                      const egl::AttributeMap &attribs) override;
    SurfaceImpl *createPixmapSurface(const egl::SurfaceState &state,
                                     NativePixmapType nativePixmap,
                                     const egl::AttributeMap &attribs) override;

    ContextImpl *createContext(const gl::State &state,
                               gl::ErrorSet *errorSet,
                               const egl::Config *configuration,
                               const gl::Context *shareContext,
                               const egl::AttributeMap &attribs) override;

    egl::ConfigSet generateConfigs() override;

    bool testDeviceLost() override;
    egl::Error restoreLostDevice(const egl::Display *display) override;

    bool isValidNativeWindow(EGLNativeWindowType window) const override;

    DeviceImpl *createDevice() override;

    egl::Error waitClient(const gl::Context *context) override;
    egl::Error waitNative(const gl::Context *context, EGLint engine) override;

    gl::Version getMaxSupportedESVersion() const override;

    void initializeFrontendFeatures(angle::FrontendFeatures *features) const override;

    void populateFeatureList(angle::FeatureList *features) override;

    RendererGL *getRenderer() const override;

  private:
    egl::Error makeCurrentSurfaceless(gl::Context *context) override;

    void generateExtensions(egl::DisplayExtensions *outExtensions) const override;
    void generateCaps(egl::Caps *outCaps) const override;

    std::shared_ptr<RendererGL> mRenderer;
    bool mOpen = false;
};

}  // namespace rx

#endif  // LIBANGLE_RENDERER_GL_AMIGA_DISPLAYAMIGA_H_
