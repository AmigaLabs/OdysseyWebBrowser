//
// DisplayAmiga.cpp: Implements the class methods for DisplayAmiga: OpenGL ES from mesa.library.
//

#include "libANGLE/renderer/gl/amiga/DisplayAmiga.h"

#include "common/debug.h"
#include "libANGLE/Display.h"
#include "libANGLE/renderer/DeviceImpl.h"
#include "libANGLE/renderer/gl/ContextGL.h"
#include "libANGLE/renderer/gl/FunctionsGL.h"
#include "libANGLE/renderer/gl/RendererGL.h"
#include "libANGLE/renderer/gl/amiga/mesa_amiga.h"
#include "libANGLE/renderer/gl/renderergl_utils.h"

namespace rx
{

namespace
{
class FunctionsGLAmiga : public FunctionsGL
{
  private:
    void *loadProcAddress(const std::string &function) const override
    {
        return angleMesaGetProcAddress(function.c_str());
    }
};

class DeviceAmiga : public DeviceImpl
{
  public:
    egl::Error initialize() override { return egl::NoError(); }
    egl::Error getAttribute(const egl::Display *display, EGLint attribute, void **outValue) override
    {
        return egl::EglBadAttribute();
    }
    void generateExtensions(egl::DeviceExtensions *outExtensions) const override {}
};
}  // anonymous namespace

DisplayAmiga::DisplayAmiga(const egl::DisplayState &state) : DisplayGL(state) {}

DisplayAmiga::~DisplayAmiga() {}

egl::Error DisplayAmiga::initialize(egl::Display *display)
{
    if (!angleMesaOpen())
    {
        return egl::EglNotInitialized() << "No OpenGL ES context from mesa.library.";
    }
    mOpen = true;

    std::unique_ptr<FunctionsGL> functions(new FunctionsGLAmiga());
    functions->initialize(display->getAttributeMap());

    mRenderer.reset(new RendererGL(std::move(functions), display->getAttributeMap(), this));

    if (mRenderer->getMaxSupportedESVersion() < gl::Version(2, 0))
    {
        return egl::EglNotInitialized() << "OpenGL ES 2.0 is not supportable.";
    }

    return DisplayGL::initialize(display);
}

void DisplayAmiga::terminate()
{
    DisplayGL::terminate();

    mRenderer.reset();
    if (mOpen)
    {
        angleMesaClose();
        mOpen = false;
    }
}

egl::Error DisplayAmiga::prepareForCall()
{
    if (!angleMesaIsOwner())
    {
        return egl::EglBadAccess() << "The context belongs to another thread.";
    }
    return egl::NoError();
}

SurfaceImpl *DisplayAmiga::createWindowSurface(const egl::SurfaceState &state,
                                               EGLNativeWindowType window,
                                               const egl::AttributeMap &attribs)
{
    UNIMPLEMENTED();
    return nullptr;
}

SurfaceImpl *DisplayAmiga::createPbufferSurface(const egl::SurfaceState &state,
                                                const egl::AttributeMap &attribs)
{
    UNIMPLEMENTED();
    return nullptr;
}

SurfaceImpl *DisplayAmiga::createPixmapSurface(const egl::SurfaceState &state,
                                               NativePixmapType nativePixmap,
                                               const egl::AttributeMap &attribs)
{
    UNIMPLEMENTED();
    return nullptr;
}

ContextImpl *DisplayAmiga::createContext(const gl::State &state,
                                         gl::ErrorSet *errorSet,
                                         const egl::Config *configuration,
                                         const gl::Context *shareContext,
                                         const egl::AttributeMap &attribs)
{
    return new ContextGL(state, errorSet, mRenderer,
                         RobustnessVideoMemoryPurgeStatus::NOT_REQUESTED);
}

DeviceImpl *DisplayAmiga::createDevice()
{
    return new DeviceAmiga();
}

egl::ConfigSet DisplayAmiga::generateConfigs()
{
    egl::ConfigSet configs;
    egl::Config config;

    bool supportsES3 = getMaxSupportedESVersion() >= gl::Version(3, 0);

    config.nativeVisualID   = 0;
    config.nativeVisualType = 0;
    config.nativeRenderable = EGL_TRUE;

    config.redSize     = 8;
    config.greenSize   = 8;
    config.blueSize    = 8;
    config.alphaSize   = 8;
    config.depthSize   = 24;
    config.stencilSize = 8;

    config.colorBufferType = EGL_RGB_BUFFER;
    config.luminanceSize   = 0;
    config.alphaMaskSize   = 0;

    config.bufferSize = config.redSize + config.greenSize + config.blueSize + config.alphaSize;

    config.transparentType = EGL_NONE;

    // There are no surfaces, only framebuffer objects
    config.maxPBufferWidth  = 0;
    config.maxPBufferHeight = 0;
    config.maxPBufferPixels = 0;
    config.surfaceType      = 0;

    config.configCaveat      = EGL_NONE;
    config.sampleBuffers     = 0;
    config.samples           = 0;
    config.level             = 0;
    config.bindToTextureRGB  = EGL_FALSE;
    config.bindToTextureRGBA = EGL_FALSE;

    config.minSwapInterval = 1;
    config.maxSwapInterval = 1;

    config.renderTargetFormat = GL_RGBA8;
    config.depthStencilFormat = GL_DEPTH24_STENCIL8;

    config.conformant     = EGL_OPENGL_ES2_BIT | (supportsES3 ? EGL_OPENGL_ES3_BIT_KHR : 0);
    config.renderableType = config.conformant;

    config.matchNativePixmap = EGL_NONE;

    config.colorComponentType = EGL_COLOR_COMPONENT_TYPE_FIXED_EXT;

    configs.add(config);
    return configs;
}

bool DisplayAmiga::testDeviceLost()
{
    return false;
}

egl::Error DisplayAmiga::restoreLostDevice(const egl::Display *display)
{
    return egl::EglBadDisplay();
}

bool DisplayAmiga::isValidNativeWindow(EGLNativeWindowType window) const
{
    return false;
}

egl::Error DisplayAmiga::waitClient(const gl::Context *context)
{
    return egl::NoError();
}

egl::Error DisplayAmiga::waitNative(const gl::Context *context, EGLint engine)
{
    return egl::NoError();
}

gl::Version DisplayAmiga::getMaxSupportedESVersion() const
{
    return mRenderer->getMaxSupportedESVersion();
}

egl::Error DisplayAmiga::makeCurrentSurfaceless(gl::Context *context)
{
    // The native context is always current
    return egl::NoError();
}

void DisplayAmiga::generateExtensions(egl::DisplayExtensions *outExtensions) const
{
    outExtensions->surfacelessContext = true;

    // One native context: textures and semaphores can be shared by all
    outExtensions->displayTextureShareGroup   = true;
    outExtensions->displaySemaphoreShareGroup = true;

    DisplayGL::generateExtensions(outExtensions);
}

void DisplayAmiga::generateCaps(egl::Caps *outCaps) const
{
    outCaps->textureNPOT = true;
}

void DisplayAmiga::initializeFrontendFeatures(angle::FrontendFeatures *features) const
{
    mRenderer->initializeFrontendFeatures(features);
}

void DisplayAmiga::populateFeatureList(angle::FeatureList *features)
{
    mRenderer->getFeatures().populateFeatureList(features);
}

RendererGL *DisplayAmiga::getRenderer() const
{
    return mRenderer.get();
}

}  // namespace rx
