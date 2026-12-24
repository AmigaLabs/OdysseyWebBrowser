#include "config.h"

#define SYSTEM_PRIVATE
#include "AcinerellaVideoDecoder.h"
#include "AcinerellaContainer.h"

#if ENABLE(VIDEO)

#include "GraphicsContext.h"
#include "GraphicsContextCairo.h"

#include <proto/exec.h>
#if OS(AMIGAOS)
#define ODYSSEY
#endif
#include <proto/dos.h>
#include <dos/dos.h>
#include <proto/muimaster.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswscale/swscale.h>
}

#include <cairo.h>

#include <proto/intuition.h>
#include <intuition/intuition.h>
#if !OS(AMIGAOS)
#include <proto/cybergraphics.h>
#include <cybergraphx/cybergraphics.h>
#define __NOLIBBASE__
#include <proto/cgxvideo.h>
#undef __NOLIBBASE__
#include <cybergraphx/cgxvideo.h>
#endif
#include <graphics/rpattr.h>
#include <proto/graphics.h>

#define D(x)
#define DSYNC(x) 
#define DOVL(x)
#define DFRAME(x) 

// #pragma GCC optimize ("O0")
// #define FORCEDECODE

#define CGXVideoBase m_cgxVideo

namespace WebCore {
namespace Acinerella {

AcinerellaVideoDecoder::AcinerellaVideoDecoder(AcinerellaDecoderClient* client, RefPtr<AcinerellaPointer> acinerella, RefPtr<AcinerellaMuxedBuffer> buffer, int index, const ac_stream_info &info, bool isLiveStream, bool isHLS)
	: AcinerellaDecoder(client, acinerella, buffer, index, info, isLiveStream, isHLS)
{
	m_fps = info.additional_info.video_info.frames_per_second;
	m_frameDuration = 1.f / m_fps;
    if (m_fps > 50)
    {
        m_otterFrames = true;
    }
	m_frameWidth = info.additional_info.video_info.frame_width;
	m_frameHeight = info.additional_info.video_info.frame_height;
    m_ismjpeg = 0 == strcmp(ac_codec_name(acinerella->instance(), index), "mjpeg");
	D(dprintf("\033[35m[VD]%s: %p fps %f %dx%d codec %s\033[0m\n", __func__, this, float(m_fps), m_frameWidth, m_frameHeight, ac_codec_name(acinerella->instance(), index)));
	
	auto decoder = acinerella->decoder(index);
	//ac_set_output_format(decoder, AC_OUTPUT_YUV420P);
    if (decoder)
        ac_decoder_set_loopfilter(decoder, int(m_client->streamSettings().m_loopFilter));
	
#if !OS(AMIGAOS)
    m_cgxVideo = OpenLibrary("cgxvideo.library", 43);
#endif
 
	m_pullThread = Thread::create("Acinerella Video Pump"_s, [this] {
		pullThreadEntryPoint();
	});
	
}

AcinerellaVideoDecoder::~AcinerellaVideoDecoder()
{
#if OS(AMIGAOS)
	if (!!m_pullThread)
	{
		m_terminating = true;
		m_pullEvent.signal();
		m_frameEvent.signal();
		m_pullThread->waitForCompletion();
		m_pullThread = nullptr;
	}
	sws_freeContext(m_swsContext);
	if (m_paintSurface)
		cairo_surface_destroy(m_paintSurface);
	if (m_spareSurface)
		cairo_surface_destroy(m_spareSurface);
#else

	D(dprintf("\033[35m[VD]%s: %p\033[0m\n", __func__, this));
	
	if (m_overlayHandle)
	{
		DetachVLayer(m_overlayHandle);
		DeleteVLayerHandle(m_overlayHandle);
		m_overlayHandle = nullptr;
	}

    if (m_cgxVideo)
        CloseLibrary(m_cgxVideo);
 
	if (!!m_pullThread)
	{
		m_pullEvent.signal();
		m_pullThread->waitForCompletion();
		m_pullThread = nullptr;
	}
#endif	
}

void AcinerellaVideoDecoder::onDecoderChanged(RefPtr<AcinerellaPointer> acinerella)
{
	auto decoder = acinerella->decoder(m_index);
	//ac_set_output_format(decoder, AC_OUTPUT_YUV420P);
    ac_decoder_set_loopfilter(decoder, int(m_client->streamSettings().m_loopFilter));
}

bool AcinerellaVideoDecoder::isReadyToPlay() const
{
	return isWarmedUp() && (m_didShowFirstFrame || m_ismjpeg);
}

bool AcinerellaVideoDecoder::isWarmedUp() const
{
	return (bufferSize() >= readAheadTime()) || m_decoderEOF || m_ismjpeg;
}

bool AcinerellaVideoDecoder::isPlaying() const
{
	return m_playing;
}

double AcinerellaVideoDecoder::position() const
{
	return m_position;
}

void AcinerellaVideoDecoder::startPlaying()
{
	D(dprintf("\033[35m[VD]%s: %p ovw %p\033[0m\n", __func__, this, m_overlayWindow));
	if (isReadyToPlay())
	{
		m_playing = true;
		onPositionChanged();
        ac_decoder_set_loopfilter(m_lastDecoder, int(m_client->streamSettings().m_loopFilter));
		m_pullEvent.signal();
		m_frameEvent.signal();
	}
}

void AcinerellaVideoDecoder::onGetReadyToPlay()
{
	D(dprintf("\033[35m[VD]%s: %p\033[0m\n", __func__, this));
	m_client->onDecoderWantsToRender(Ref{*this});
}

void AcinerellaVideoDecoder::stopPlaying()
{
	D(dprintf("\033[35m[VD]%s: %p\033[0m\n", __func__, this));
	m_playing = false;
	m_pullEvent.signal();

	auto lock = Locker(m_audioLock);
	m_hasAudioPosition = false;
}

void AcinerellaVideoDecoder::onThreadShutdown()
{
	D(dprintf("\033[35m[VD]%s: %p\033[0m\n", __func__, this));
	m_pullEvent.signal();
	m_frameEvent.signal();
	D(dprintf("\033[35m[VD]%s: %p done\033[0m\n", __func__, this));
}

void AcinerellaVideoDecoder::onTerminate()
{
	D(dprintf("\033[35m[VD]%s: %p\033[0m\n", __func__, this));
	m_pullEvent.signal();
	m_frameEvent.signal();
	if (!!m_pullThread)
		m_pullThread->waitForCompletion();
	m_pullThread = nullptr;
	D(dprintf("\033[35m[VD]%s: %p done\033[0m\n", __func__, this));

#if !OS(AMIGAOS)
	auto lock = Locker(m_lock);
	if (m_overlayHandle)
	{
		DetachVLayer(m_overlayHandle);
		DeleteVLayerHandle(m_overlayHandle);
		m_overlayHandle = nullptr;
	}
#endif
}

void AcinerellaVideoDecoder::onFrameDecoded(const AcinerellaDecodedFrame &frame)
{
	m_bufferedSeconds += m_frameDuration;
	DFRAME(dprintf("\033[35m[VD]%s: %p [>> %f pts %f]\033[0m\n", __func__, this, float(m_bufferedSeconds), float(frame.pts())));

	auto *avframe = frame.frame();

    // YT nominally marks both audio and video correctly these days, so this is normally unnecessary
    // would have to be synced with audio decoder code!
    #if 0
	if (m_isHLS && avframe->timecode <= 0.0)
	{
		auto *nonconstframe = const_cast<ac_decoder_frame *>(avframe);
		nonconstframe->timecode = m_liveTimeCode;
		m_liveTimeCode += m_frameDuration;
	}
    #endif

	m_pullEvent.signal();
#if OS(AMIGAOS)
	if (!m_didShowFirstFrame)
#else
	if (!m_didShowFirstFrame && m_overlayHandle)
#endif
	{
	// caled under locks!
		showFirstFrame(false);
	}
 
    if (m_ismjpeg)
    {
        m_decoderEOF = true;
        m_bufferedSeconds = 30;
    }
}

void AcinerellaVideoDecoder::flush(bool willSeek)
{
	DSYNC(dprintf("\033[35m[VD]%s: %p\033[0m\n", __func__, this));
	AcinerellaDecoder::flush(willSeek);
    if (willSeek)
        m_hasAudioPosition = false;
	m_bufferedSeconds = 0;
	m_liveTimeCode = 0;
}

void AcinerellaVideoDecoder::dumpStatus()
{
	auto lock = Locker(m_lock);
#if !OS(AMIGAOS)
	dprintf("[\033[35mV]: WM %d IR %d PL %d BUF %f POS %f FIRSTFRAME %d DECFR %d LIVE %d EOF %d\033[0m\n",
		isWarmedUp(), isReadyToPlay(), isPlaying(), float(bufferSize()), float(position()), m_didShowFirstFrame, m_decodedFrames.size(), m_isLive, m_decoderEOF);
#endif
}

void AcinerellaVideoDecoder::setAudioPresentationTime(double apts)
{
	DSYNC(dprintf("\033[35m[VD]%s: %p -> %f\033[0m\n", __func__, this, float(apts)));

	{
		auto lock = Locker(m_audioLock);
		m_audioPositionRealTime = MonotonicTime::now();
		m_audioPosition = apts;
		m_hasAudioPosition = true;
	}

    m_frameEvent.signal(); // abort a possible long sleep
}

void AcinerellaVideoDecoder::clearAudioPresentationTime()
{
	{
		auto lock = Locker(m_audioLock);
		m_hasAudioPosition = false;
	}

    m_frameEvent.signal(); // abort a possible long sleep
}

bool AcinerellaVideoDecoder::getAudioPresentationTime(double &time)
{
	auto lock = Locker(m_audioLock);

	if (m_hasAudioPosition)
	{
		// Audio should be here...
		time = m_audioPosition + (MonotonicTime::now() - m_audioPositionRealTime).value();
		
		// In case of a stall, don't over-report the audio position, but cause a stall on the video pipeline too!
		time = std::min(time, m_audioPosition + 0.5);
		
		return true;
	}
	
	DSYNC(dprintf("\033[35m[VD]%s: no audio pos\033[0m\n", __func__, this));
	
	return false;
}

void AcinerellaVideoDecoder::setOverlayWindowCoords(struct ::Window *w, int scrollx, int scrolly, int mleft, int mtop, int mright, int mbottom, int width, int height)
{
#if !OS(AMIGAOS)

	{
		auto lock = Locker(m_lock);
		
		DOVL(dprintf("\033[35m[VD]%s: window %p %d %d %d %d element %d %d\033[0m\n", __func__, w, mleft, mtop, mright, mbottom, width, height));

		(void)scrollx;
		(void)scrolly;

		m_outerX = mleft;
		m_outerY = mtop;
		m_outerX2 = mright;
		m_outerY2 = mbottom;
		m_visibleWidth = width;
		m_visibleHeight = height;

		if (w)
		{
			m_windowWidth = w->Width;
			m_windowHeight = w->Height;
		}

		if (m_overlayWindow != w)
		{
			if (m_overlayHandle)
			{
				DetachVLayer(m_overlayHandle);
				DeleteVLayerHandle(m_overlayHandle);
				m_overlayHandle = nullptr;
			}

			m_overlayWindow = w;
			m_didShowFirstFrame = false;
			
			if (m_overlayWindow && !m_terminating && m_cgxVideo && width > 0 && height > 0)
			{
				m_overlayHandle = CreateVLayerHandleTags(m_overlayWindow->WScreen,
					VOA_SrcType, SRCFMT_YCbCr420,
					VOA_UseColorKey, TRUE,
					VOA_UseBackfill, FALSE,
					VOA_SrcWidth, m_frameWidth & -8,
					VOA_SrcHeight, m_frameHeight & -2,
					VOA_DoubleBuffer, TRUE,
					TAG_DONE);
			
				if (m_overlayHandle)
				{
					AttachVLayerTags(m_overlayHandle, m_overlayWindow, VOA_ColorKeyFill, FALSE, TAG_DONE);
					m_overlayFillColor = GetVLayerAttr(m_overlayHandle, VOA_ColorKey);
					DOVL(dprintf("\033[35m[VD]%s: fill %08lx\033[0m\n", __func__, m_overlayFillColor));
					m_pullEvent.signal();
					
					dispatch([this]() {
						showFirstFrame(true);
					});
				}
				else
				{
					WTF::callOnMainThread([width = m_frameWidth, height = m_frameHeight] {
						MUI_Request(NULL, NULL, 0, (char *)"WkWebView: Overlay", (char *)"OK", (char *)"Failed opening overlay @ %ldx%ld!", width, height);
					});
//					dprintf("\033[35m[VD]%s: failed creating vlayer for size %d %d\033[0m\n", __func__, m_frameWidth, m_frameHeight);
				}
			}
		}
	}

	if (m_overlayHandle && m_paintX2 > 0)
	{
		updateOverlayCoords();
	}
#endif	
}

void AcinerellaVideoDecoder::showFirstFrame(bool locks)
{
	bool didShowFrame = false;

	if (locks)
	{
		auto lock = Locker(m_lock);
		if (m_decodedFrames.size())
		{
			m_position = m_decodedFrames.first().pts();
			blitFrameLocked();
			didShowFrame = true;
		}
	}
	else
	{
		if (m_decodedFrames.size())
		{
			m_position = m_decodedFrames.first().pts();
			blitFrameLocked();
			didShowFrame = true;
		}
	}

    DFRAME(dprintf("\033[35m[VD]%s: dishow %d\033[0m\n", __func__, didShowFrame));

	if (didShowFrame)
	{
		m_didShowFirstFrame = true;
		onPositionChanged();
		onReadyToPlay();
	}
}

void AcinerellaVideoDecoder::onCoolDown()
{
	setOverlayWindowCoords(nullptr, 0, 0, 0, 0, 0, 0, 0, 0);
}

#if OS(AMIGAOS)
void AcinerellaVideoDecoder::updateOverlayCoords()
{
}
#else
void AcinerellaVideoDecoder::updateOverlayCoords()
{
	int offsetX = 0;
	int offsetY = 0;

	double frameRatio = double(m_frameWidth) / double(m_frameHeight);
	double frameRevRatio = double(m_frameHeight) / double(m_frameWidth);
	double visibleRatio = double(m_visibleWidth) / double(m_visibleHeight);

	DOVL(dprintf("\033[35m[VD]%s: frameratio %f frameRevRatio %f visibleRatio %f\033[0m\n", __func__, float(frameRatio), float(frameRevRatio), float(visibleRatio)));
	DOVL(dprintf("\033[35m[VD] visibleWith %d visibleHeight %d frameWidth %d frameHeight %d\033[0m\n", m_visibleWidth, m_visibleHeight, m_frameWidth, m_frameHeight));

	if (frameRatio < visibleRatio)
	{
		offsetX = m_visibleWidth - (double(m_visibleHeight) * frameRatio);
		offsetX /= 2;
	}
	else
	{
		offsetY = m_visibleHeight - (double(m_visibleWidth) * frameRevRatio);
		offsetY /= 2;
	}
//	offsetX = 0;
//	offsetY = 0;

	auto lock = Locker(m_lock);
	if (m_overlayHandle)
	{
		SetVLayerAttrTags(m_overlayHandle,
			VOA_LeftIndent, m_outerX + offsetX,
			VOA_TopIndent, m_outerY + offsetY,
			VOA_RightIndent, m_outerX2 + offsetX,
			VOA_BottomIndent, m_outerY2 + offsetY,
			TAG_DONE);

		DOVL(dprintf("\033[35m[VD]%s: setting vlayer bounds %d %d %d %d win %d %d\033[0m\n", __func__,
			m_outerX + offsetX,
			m_outerY + offsetY,
			m_outerX2 + offsetX,
			m_outerY2 + offsetY,
			m_overlayWindow->Width,
			m_overlayWindow->Height));
	}
}
#endif

#if OS(AMIGAOS)
void AcinerellaVideoDecoder::paint(GraphicsContext& gc, const FloatRect& rect)
{
	cairo_surface_t* surface = nullptr;
	int x = roundf(rect.x()), y = roundf(rect.y());
	int width = roundf(rect.maxX()) - x, height = roundf(rect.maxY()) - y;

	if (width <= 0 || height <= 0)
		return;

	{
		Locker lock { m_paintLock };
		// The next frames come in this size (sws_scale() is far quicker with an even width)
		m_paintWidth = (width + 1) & ~1;
		m_paintHeight = height;
		m_repaintRequested = MonotonicTime();
		if (m_paintSurface)
			surface = cairo_surface_reference(m_paintSurface);
	}

	if (!surface)
		return;

	int surfaceWidth = cairo_image_surface_get_width(surface);
	int surfaceHeight = cairo_image_surface_get_height(surface);
	cairo_t* cr = gc.platformContext()->cr();

	cairo_save(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_antialias(cr, CAIRO_ANTIALIAS_NONE);
	cairo_translate(cr, x, y);
	cairo_rectangle(cr, 0, 0, width, height);
	cairo_clip(cr);
	if (surfaceWidth != ((width + 1) & ~1) || surfaceHeight != height)
		cairo_scale(cr, double(width) / surfaceWidth, double(height) / surfaceHeight);
	cairo_set_source_surface(cr, surface, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
	cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
	cairo_paint(cr);
	cairo_restore(cr);
	cairo_surface_destroy(surface);
}

// Converts a frame to the pixels of the page, away from the main thread, and asks for a repaint
void AcinerellaVideoDecoder::publishFrame(const AVFrame *frame)
{
	if (!frame || !frame->data[0] || frame->width <= 0 || frame->height <= 0)
		return;

	Locker convertLock { m_convertLock };
	int width, height;
	cairo_surface_t* surface = nullptr;

	{
		Locker lock { m_paintLock };
		width = m_paintWidth ? m_paintWidth : frame->width;
		height = m_paintHeight ? m_paintHeight : frame->height;
		std::swap(surface, m_spareSurface);
	}

	// A surface the main thread still draws from is left to it
	if (surface && (cairo_surface_get_reference_count(surface) != 1
		|| cairo_image_surface_get_width(surface) != width || cairo_image_surface_get_height(surface) != height))
	{
		cairo_surface_destroy(surface);
		surface = nullptr;
	}
	if (!surface)
		surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, width, height);
	if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS)
	{
		cairo_surface_destroy(surface);
		return;
	}

	m_swsContext = sws_getCachedContext(m_swsContext, frame->width, frame->height, AVPixelFormat(frame->format),
		width, height, AV_PIX_FMT_RGB32, SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
	if (!m_swsContext)
	{
		cairo_surface_destroy(surface);
		return;
	}

	bool bt709 = frame->colorspace == AVCOL_SPC_BT709 || (frame->colorspace == AVCOL_SPC_UNSPECIFIED && frame->height >= 720);
	const int *matrix = sws_getCoefficients(bt709 ? SWS_CS_ITU709 : SWS_CS_ITU601);
	sws_setColorspaceDetails(m_swsContext, matrix, frame->color_range == AVCOL_RANGE_JPEG, matrix, 1, 0, 1 << 16, 1 << 16);

	uint8_t *data[4] = { cairo_image_surface_get_data(surface), nullptr, nullptr, nullptr };
	int stride[4] = { cairo_image_surface_get_stride(surface), 0, 0, 0 };
	cairo_surface_flush(surface);
	sws_scale(m_swsContext, frame->data, frame->linesize, 0, frame->height, data, stride);
	cairo_surface_mark_dirty(surface);

	bool wantsRepaint = false;
	{
		Locker lock { m_paintLock };
		m_spareSurface = m_paintSurface;
		m_paintSurface = surface;

		// One request at a time; an old one may have been lost with a hidden page
		auto now = MonotonicTime::now();
		if (now - m_repaintRequested > 1_s)
		{
			m_repaintRequested = now;
			wantsRepaint = true;
		}
	}

	if (wantsRepaint && m_client)
		m_client->onDecoderWantsToRender(Ref{*this});
}
#else
void AcinerellaVideoDecoder::paint(GraphicsContext& gc, const FloatRect& rect)
{
	WebCore::GraphicsContextCairo *context = gc.platformContext();
	cairo_t* cr = context->cr();
	cairo_save(cr);
	cairo_set_source_rgb(cr, double((m_overlayFillColor >> 16) & 0xff) / 255.0, double((m_overlayFillColor >> 8) & 0xff) / 255.0,
		double(m_overlayFillColor & 0xff) / 255.0);
	cairo_rectangle(cr, rect.x(), rect.y(), rect.width(), rect.height());
	cairo_fill(cr);
	cairo_restore(cr);

	bool needsToSetCoords = m_paintX != rect.x() || m_paintY != rect.y() || m_paintX2 != ((rect.x() + rect.width()) - 1) || m_paintY2 != ((rect.y() + rect.height()) - 1);

	m_paintX = rect.x();
	m_paintY = rect.y();
	m_paintX2 = (rect.x() + rect.width()) - 1;
	m_paintY2 = (rect.y() + rect.height()) - 1;

	if (needsToSetCoords && m_client)
	{
		m_client->onDecoderRenderUpdate(Ref{*this});
	}
}
#endif

#if OS(AMIGAOS)
void AcinerellaVideoDecoder::blitFrameLocked()
{
	if (m_decodedFrames.size())
		publishFrame(ac_get_frame_real(m_decodedFrames.first().frame()));
}
#else
void AcinerellaVideoDecoder::blitFrameLocked()
{
	if (m_overlayHandle && m_decodedFrames.size())
	{
		auto *frame = m_decodedFrames.first().frame();
		auto *avFrame = ac_get_frame_real(frame);

		if (avFrame && ((avFrame->width != m_frameWidth) || (avFrame->height != m_frameHeight)))
		{
			if (m_frameSizeTransition)
				return;
			m_frameSizeTransition = true;

			WTF::callOnMainThread([this, width = avFrame->width, height = avFrame->height, protectedThis = Ref{*this}]() {
				auto lock = Locker(m_lock);
				
				m_frameWidth = width;
				m_frameHeight = height;

				if (m_overlayHandle)
				{
					DetachVLayer(m_overlayHandle);
					DeleteVLayerHandle(m_overlayHandle);
					m_overlayHandle = nullptr;

					m_overlayHandle = CreateVLayerHandleTags(m_overlayWindow->WScreen,
						VOA_SrcType, SRCFMT_YCbCr420,
						VOA_UseColorKey, TRUE,
						VOA_UseBackfill, FALSE,
						VOA_SrcWidth, m_frameWidth & -8,
						VOA_SrcHeight, m_frameHeight & -2,
						VOA_DoubleBuffer, TRUE,
						TAG_DONE);
				
					if (m_overlayHandle)
					{
						AttachVLayerTags(m_overlayHandle, m_overlayWindow, VOA_ColorKeyFill, FALSE, TAG_DONE);
						m_overlayFillColor = GetVLayerAttr(m_overlayHandle, VOA_ColorKey);
					}

				}

				m_frameSizeTransition = false;
			});

			return;
		}

		if (avFrame && avFrame->data[0] && avFrame->data[1] && avFrame->data[2] &&
			avFrame->linesize[0] > 0 && avFrame->linesize[1] > 0 && avFrame->linesize[2] > 0)
		{
			int w = m_frameWidth & -8;
			int h = m_frameHeight & -2;
			int x = 0;
			int y = 0;
		
			UBYTE *pY, *pCb, *pCr;
			UBYTE *sY, *sCb, *sCr;
			ULONG ptY, stY, ptCb, stCb, ptCr, stCr;
			ULONG w2 = w >> 1;

			h &= -2;
			w &= -2;
	
			sY   = avFrame->data[0];
			sCb  = avFrame->data[1];
			sCr  = avFrame->data[2];
			stY  = avFrame->linesize[0];
			stCb = avFrame->linesize[1];
			stCr = avFrame->linesize[2];
			
			LockVLayer(m_overlayHandle);

			ptY = GetVLayerAttr(m_overlayHandle, VOA_Modulo) >> 1;
			ptCr = ptCb = ptY >> 1;
			pY = (UBYTE *)GetVLayerAttr(m_overlayHandle, VOA_BaseAddress);
			pCb = pY + (ptY * m_frameHeight);
			pCr = pCb + ((ptCb * m_frameHeight) >> 1);
			pY += (y * ptY) + x;
			pCb += ((y * ptCb) >> 1) + (x >> 1);
			pCr += ((y * ptCr) >> 1) + (x >> 1);

			if (stY == ptY && w == m_frameWidth)
			{
				memcpy(pY, sY, ptY * h);
				memcpy(pCb, sCb, (ptCb * h) >> 1);
				memcpy(pCr, sCr, (ptCr * h) >> 1);
			}
			else do
			{
				memcpy(pY, sY, w);

				pY += ptY;
				sY += stY;

				memcpy(pY, sY, w);
				memcpy(pCb, sCb, w2);
				memcpy(pCr, sCr, w2);

				sY += stY;
				sCb += stCb;
				sCr += stCr;

				pY += ptY;
				pCb += ptCb;
				pCr += ptCr;

				h -= 2;
			} while (h > 0);

			UnlockVLayer(m_overlayHandle);
		}
	}
}
#endif

void AcinerellaVideoDecoder::pullThreadEntryPoint()
{
	D(dprintf("\033[36m[VD]%s: %p\033[0m\n", __func__, this));
	SetTaskPri(FindTask(0), 1);

	while (!m_terminating)
	{
		m_pullEvent.waitFor(5_s);

#ifdef FORCEDECODE
		if (m_playing && !m_terminating)
#else
#if OS(AMIGAOS)
		if ((!m_didShowFirstFrame || m_playing) && !m_terminating)
#else
		if ((!m_didShowFirstFrame || m_playing) && !m_terminating && m_overlayHandle)
#endif
#endif
		{
			// D(dprintf("\033[36m[VD]%s: %p nf\033[0m\n", __func__, this));
			bool dropFrame = false;
			bool didShowFrame = false;

			while (m_playing && !m_terminating)
			{
				Seconds sleepFor = 0_s;
				double pts;

				// Grab time point (disregarding time it takes to swap vlayer buffers)
				auto timeDisplayed = MonotonicTime::now();
#if OS(AMIGAOS)
				AVFrame *frameToPublish = nullptr;
#endif

				{
					auto lock = Locker(m_lock);

                    if (m_otterFrames && 1 == (m_frameCount & 1))
                        dropFrame = true;

					// Show previous frame
					if (dropFrame)
					{
						if (m_decodedFrames.size())
						{
							pts = m_decodedFrames.first().pts();
							m_position = pts;
							m_decodedFrames.removeFirst();
							m_bufferedSeconds -= m_frameDuration;
							dropFrame = false;
							m_frameCount++;
							m_droppedFrameCount++;
						}
						else
						{
							break;
						}
					}
					else
					{
						if (m_decodedFrames.size())
						{
#if !OS(AMIGAOS)
							if (m_overlayHandle)
								SwapVLayerBuffer(m_overlayHandle);
#endif

							// Store current frame's pts
							pts = m_decodedFrames.first().pts();
							m_position = pts;
							
#if OS(AMIGAOS)
							// Converted below, while the decoder goes on
							av_frame_free(&frameToPublish);
							frameToPublish = av_frame_clone(ac_get_frame_real(m_decodedFrames.first().frame()));
#else
							// Blit the frame into overlay backbuffer
							blitFrameLocked();
#endif

							// Pop the frame
							m_decodedFrames.removeFirst();
							m_bufferedSeconds -= m_frameDuration;

							m_frameCount++;
							didShowFrame = true;
						}
						else
						{
							break;
						}
					}
				}

#if OS(AMIGAOS)
				if (frameToPublish)
				{
					publishFrame(frameToPublish);
					av_frame_free(&frameToPublish);
				}
#endif

				bool changePosition = 0 == (m_frameCount % std::max(1, int(m_fps)));

				dispatch([this, changePosition, didShowFrame]() {
                    if (changePosition)
                    {
                        onPositionChanged();
#if !OS(AMIGAOS)
                        HIDInput();
#endif
                    }

					if (didShowFrame && !m_didShowFirstFrame)
					{
						m_didShowFirstFrame = true;
						onReadyToPlay();
					}

					decodeUntilBufferFull();
				});

resync:
				double audioAt = -1;
				bool canDropFrames = false;

				while (m_playing && !m_terminating)
				{
					{
						auto lock = Locker(m_lock);

						// Get next presentation time
						if (m_decodedFrames.size())
						{
							double nextPts = m_decodedFrames.first().pts();

							if (nextPts <= pts)
							{
								sleepFor = Seconds(m_frameDuration);
								sleepFor -= MonotonicTime::now() - timeDisplayed;
							}
							else
							{
								if (getAudioPresentationTime(audioAt))
								{
									sleepFor = Seconds(nextPts - audioAt);
									if (audioAt > 0.5)
										canDropFrames = true;
								}
								else
								{
									// Sleep for the duration of last frame - time we've already spent
									sleepFor = Seconds(nextPts - pts);
									sleepFor -= MonotonicTime::now() - timeDisplayed;
								}
							}

							DSYNC(dprintf("\033[36m[VD]%s%p: pts %f npts %f next frame in %f diff pts %f audio at %f\033[0m\n", "PTE", this, float(pts), float(nextPts), float(sleepFor.value()), float(nextPts - pts),
								float(audioAt)));
								
							break;
						}
                        else if (m_decoderEOF)
                        {
                            dispatch([this, protectedThis(Ref{*this})]() {
                                stopPlaying();
                                if (!m_terminating)
                                {
                                    m_position = m_duration;
                                    onPositionChanged();
                                    onEnded();
                                }
                            });
                        }
					}

					m_pullEvent.waitFor(5_s);
				}

				if (sleepFor.value() > 0.0)
				{
					if (sleepFor.value() > (m_frameDuration * 10))
					{
						DSYNC(dprintf("\033[36m[VD]%s: long sleep %f to catch to %f\033[0m\n", __func__, float(sleepFor.value()), float(audioAt)));
                        if (m_frameEvent.waitFor(10_s))
                            goto resync;
					}
                    else
                    {
                        // waitFor returns true if sleep was aborted, let's check the time before eating a frame...
                        if (m_frameEvent.waitFor(sleepFor))
                            goto resync;
                    }
				}
				else if (m_canDropKeyFrames && canDropFrames && sleepFor.value() < -1.0)
				{
					DSYNC(dprintf("\033[36m[VD]%s: dropping video frames until %f\033[0m\n", __func__, float(audioAt) + 1.0));
					
					{
						auto lock = Locker(m_lock);
						while (m_decodedFrames.size())
						{
							auto pts = m_decodedFrames.first().pts();
							if (pts >= audioAt + 0.5)
								break;
							DSYNC(dprintf("\033[36m[VD]%s: droppped frame at %f\033[0m\n", __func__, float(pts)));
							m_decodedFrames.removeFirst();
							m_bufferedSeconds -= m_frameDuration;
						}
					}
						
					dropUntilPTS(audioAt + 0.5);
				}
				else if (sleepFor.value() < -(m_frameDuration * 0.1))
				{
					dropFrame = true;
				}
			}
		}

	}
}

}
}

#endif
