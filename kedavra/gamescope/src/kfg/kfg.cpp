// SPDX-License-Identifier: GPL-3.0-or-later
//
// KEDAVRA frame generation inside Gamescope. See kfg.hpp for the data flow.

#include "kfg_native_cadence.hpp"
#include "kfg_present_match.hpp"
#include "kfg_analysis_timing.hpp"
#include "kfg_resource_policy.hpp"
#include "kfg_hud_file.hpp"
#include "kfg_plan_bindings.hpp"
#include "kfg.hpp"

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

#include <sys/stat.h>

#include "convar.h"
#include "log.hpp"
#include "rendervulkan.hpp"

#include "kfg_plan.h"
#include "kfg_auto.h"
#include "kfg_sched.h"
#include "kfg_vector.hpp"
#include "kfg_display.hpp"
#include "kfg_beat.hpp"
#include "kfg_predict.h"
#include "kfg_pad.hpp"

uint64_t get_time_in_nanos();

namespace kfg
{
	static LogScope kfg_log( "kfg" );

	gamescope::ConVar<int> cv_kfg_multiplier{ "kfg_multiplier", 0, "KEDAVRA frame generation: 0 = off, 1 = auto (x2 to x3 from the game's frame rate; to x3.75 with kfg_auto_floor), 2 = x2, 3 = x3." };
	gamescope::ConVar<int> cv_kfg_base_fps{ "kfg_base_fps", 0, "KEDAVRA base frame cap: the game is limited to this many frames per second before generation fills the refresh (any value from 20 up; 0 = from kfg_multiplier). Needs kfg_multiplier != 0." };

	// String convars are set by gamescopectl on the Wayland server thread while the
	// compositor thread reads them; assigning a std::string under a concurrent reader is
	// a use-after-free (stopping a trace crashed the session on the Deck). The callback
	// copies each new value under a lock and the compositor reads only that copy.
	static std::mutex g_CvarMutex;
	static std::string g_sStatusPath;

	static std::string CvarCopy( const std::string &s )
	{
		std::scoped_lock lock( g_CvarMutex );
		return s;
	}

	static auto CopyTo( std::string &dst )
	{
		return [&dst]( gamescope::ConVar<std::string> &cv )
		{
			std::scoped_lock lock( g_CvarMutex );
			dst = cv.Get();
		};
	}

	gamescope::ConVar<std::string> cv_kfg_status{ "kfg_status", "", "JSON status file, rewritten once per second. Empty = $XDG_RUNTIME_DIR/kedavra-status.json.", CopyTo( g_sStatusPath ) };

	gamescope::ConVar<int> cv_kfg_budget_us{ "kfg_budget_us", 4000, "GPU time of KEDAVRA passes per composite above which a frame counts as over budget." };
	// A controller sets kfg_multiplier and kfg_base_fps, then kfg_policy to a new
	// revision; the status file echoes the revision with the values in force, so the
	// controller knows its whole policy arrived.
	gamescope::ConVar<int> cv_kfg_auto_floor{ "kfg_auto_floor", 0, "Lowest base cap Auto may use, in fps: 0 = refresh / 3 (x3, at least 30); down to 24 or refresh / 4, whichever is higher (90 Hz: 24, x3.75; 60 Hz: 24, x2.5; 120 Hz: 30, x4)." };
	gamescope::ConVar<int> cv_kfg_analysis_pixels{ "kfg_analysis_pixels", 1536 * 960, "Pixel count KEDAVRA's motion analysis works at: larger games (1080p, 4K) are analysed scaled down to it and only the final warp runs at their own size. 0 = always the game's own size." };
	gamescope::ConVar<bool> cv_kfg_hold_vrr{ "kfg_hold_vrr", true, "With generation on (Auto or a fixed mode), keep the display at its fixed refresh rate: generated frames need a vblank grid, which adaptive sync (VRR) does not give." };
	gamescope::ConVar<bool> cv_kfg_hdr{ "kfg_hdr", true, "Generate HDR games too (HDR10 PQ and scRGB, in float frames). false = HDR games pass through untouched." };
	gamescope::ConVar<int> cv_kfg_policy{ "kfg_policy", 0, "Policy revision of the controller that set the kfg convars, echoed in the status file." };

    // Current native, previous native and one rotating slot. Outputs never seed motion.
    static constexpr uint32_t k_uRing = 3;
	static constexpr uint32_t k_uTimingSlots = 16;
	static constexpr uint32_t k_uTimingQueries = 2;  // generation start and end
	static constexpr uint32_t k_uAnalysisSlots = 8;  // analysis submissions timed in flight (start, end each)

	struct Frame_t
	{
		uint64_t ulID = 0;
		uint64_t ulLatchNs = 0;
		uint64_t ulIntervalNs = 0;
		uint64_t ulPrevID = 0;      // the frame the pair analysis of this one used; 0 = none
		bool bValid = false;
        bool bAnalysisReady = false;
        uint64_t analysisSeq = 0;
        VkDeviceSize statsOffset = 0;
		gamescope::OwningRc<CVulkanTexture> pColor;
		gamescope::OwningRc<CVulkanTexture> pLuma[ KFG_LEVELS + 1 ];
		gamescope::OwningRc<CVulkanTexture> pFlow[ KFG_LEVELS + 1 ];  // pair (ulPrevID, ulID)
		gamescope::OwningRc<CVulkanTexture> pStats;
		gamescope::OwningRc<CVulkanTexture> pPairSelect;  // the pair's selection field, for all its phases
	};

	struct TraceRow_t
	{
		int64_t nVBlank;
		uint64_t ulFlipNs;
		kfg_decision decision;
		bool cutRepeat, unverified;
        bool bBypass;          // the composite did not apply the decision
		uint64_t ulRefreshNs;
		uint32_t uMultiplier;
        bool vectorLive,between,project,fallback,assisted;
	};

	struct State_t
	{
        KfgForecast forecast;
        KfgVector vec;
		kfg_sched sched;
		bool bInit = false;
		uint32_t uMultiplier = 1;

		KfgBeat beat;
        uint64_t ulGridPeriod=0;

        uint64_t ulLastCommitID = 0;
		uint32_t uLastAppID = 0;
		uint32_t uWidth = 0, uHeight = 0;
		int nTransfer = KFG_TRANSFER_SDR;  // of the ring and outputs (enum kfg_transfer)

		Frame_t frames[ k_uRing ];
		uint32_t uNextFrame = 0;
		gamescope::OwningRc<CVulkanTexture> pOutput[ 2 ];
		uint32_t uNextOutput = 0;
		gamescope::Rc<CVulkanTexture> pLastShown;  // what REPEAT shows again

		// Paint in progress.
		bool bPending = false;
		// Motion analysis of the newest source, submitted after this paint's composite.
		kfg_plan analysisPlan = {};
		bool bAnalysisQueued = false;
		uint32_t uAnalysisNext = 0;  // first pass not yet submitted
		// Multiplier picked from the game's own frame rate (kfg_multiplier 1).
		kfg_auto autoc = {};
		bool bAutoInit = false;
		int nAutoFloor = 0;       // kfg_auto_floor the Auto controller was built with
		bool bApplied = false, bGenerateRecorded = false;
		bool bNewSource = false;
		uint64_t ulPendingID = 0;
		int64_t nPendingVBlank = 0;
		kfg_decision pending{};

		// Counters (status file).
		uint64_t ulPaints = 0, ulApplied = 0, ulBypass = 0, ulRingMiss = 0, ulUnsupported = 0;
		uint64_t ulOverBudget = 0, ulSources = 0, ulLastSourceNs = 0;

        uint64_t reassessed=0;
        KfgNativeCadence nativeCadence;
        uint64_t observedRefreshNs = 0;
		bool bSteamUI = false;  // the Steam client is the base plane (its menus, not the game)
		bool bVRRHeld = false;  // adaptive sync was asked for and is held off for generation
		uint32_t uAnalysisPixels = 0;  // kfg_analysis_pixels the images were made for
        uint64_t analysisFrameID = 0;
        uint64_t analysisSerial = 0;
        bool analysisHasPair = false;
		uint32_t uPaintAppID = 0;  // app id of the base plane at the last paint (diagnostics)
		int nLayer0Format = 0, nLayer0Colorspace = 0;  // last layer 0 that generation could not take
		const char *pszLastProblem = "none";
		double flGpuUsLast = 0, flGpuUsMax = 0, flGpuUsSum = 0;
		uint64_t ulGpuSamples = 0;
		uint64_t ulLastStatusNs = 0;

		// GPU timestamps.
		VkQueryPool queryPool = VK_NULL_HANDLE;
		bool bQueryUnsupported = false;
		double flPeriodNs = 1.0;
		uint64_t ulValidMask = ~0ull;
		uint32_t uNextQuery = 0;
		struct PendingTiming { uint32_t slot; bool prediction, current; };
        std::deque<PendingTiming> pendingQueries;
        uint64_t predictedSamples = 0;
        double predictedUsSum = 0., predictedUsLast = 0.;
		// Analysis submissions (not in gpu_us): their own pool, {slot, part 2} in flight.
		VkQueryPool analysisPool = VK_NULL_HANDLE;
		uint32_t uNextAnalysisQuery = 0;
        struct AnalysisQuery { uint32_t slot; uint64_t serial; bool first, last, pair; };
        std::deque<AnalysisQuery> pendingAnalysis;
        KfgAnalysisTiming analysisTiming;
        KfgAnalysisWindow analysisWindow;
        bool analysisTimingFailed = false;
		double flAnalysisUsLast = 0, flAnalysisUsSum = 0;
		uint64_t ulAnalysisPairs = 0;

        bool cutRepeat = false, unverified = false, checkChange=false;
        gamescope::OwningRc<CVulkanTexture> pWitness;
        VkDeviceSize witnessOffset=0;
        KfgPad pad;
        KfgIntent intent;
	};

	static State_t g_State;
	static int RefreshHz();
	static int BaseCapFPS( int nRefreshHz );
	static int ManualBaseFPS( int nRefreshHz );

	// Presented decisions waiting for their page flip (steamcompmgr -> KMS thread)
	// and flipped rows waiting to be written (KMS thread -> steamcompmgr).
	static std::mutex g_TraceMutex;
	static KfgPresentMatch<TraceRow_t> g_InFlight;
    // Access only under g_TraceMutex, including the status snapshot.
    static KfgDisplay g_Display;
    static uint64_t g_onTime=0;
	// Every KMS page flip of the output (KMS thread), for the displayed frame rate.
	struct VectorFlips { uint64_t real,project,between,hold,fallback,retimed,intent,miss; };
    static VectorFlips vectorFlips{};
    static std::atomic<uint64_t> flipReal{}, flipGen{}, flipRepeat{}, flipUnknown{}, flipMissed{}, flipUneven{}, flipCut{};
	static std::atomic<uint64_t> g_ulFlips{ 0 };

	// ---------------------------------------------------------------- on-screen HUD
	//
	// The Decky plugin renders the HUD (rings with the displayed and the game's frame
	// rate) into a BGRA bitmap and publishes it atomically. Gamescope shows it as one
	// more layer of every composited frame, so it counts what reaches the screen,
	// generated frames included. File: 8 x u32 header {magic 'KFGH', version 1, width,
	// height, corner 0-3 (TL, TR, BL, BR), margin px, sequence, 0}, then w*h*4 bytes.


	struct Hud_t
	{
		gamescope::OwningRc<CVulkanTexture> pTex;
		std::vector<uint8_t> pixels;
		uint32_t uWidth = 0, uHeight = 0, uCorner = 0, uMargin = 12;
		uint32_t uOutputHeight = 0;  // of the last composite (a TV can be 2160 with a 1080p game)
		uint64_t ulLastPollNs = 0;
		KfgHudFile file{nullptr, &std::fclose};
        struct stat identity{};
		bool bVisible = false;
		bool bUpload = false;  // pixels changed, copy them in the next composite
	};
	static Hud_t g_Hud;
	static constexpr uint32_t k_uHudMagic = 0x4847464b;  // "KFGH"
	static constexpr uint32_t k_uHudMaxBytes = 1024u * 1024u;
	static constexpr int k_nHudZpos = 4;  // with the cursor, above the game and overlays

	static void HudPoll( uint64_t ulNow )
	{
		Hud_t &h = g_Hud;
		if ( ulNow - h.ulLastPollNs < 1'000'000'000ull )
			return;
		h.ulLastPollNs = ulNow;
        constexpr const char *sPath = "/dev/shm/gfg-lite-hud.raw";
        const auto hide = [&h] {
            h.bVisible = h.bUpload = false;
            h.file.reset();
            h.pTex = nullptr;
            h.pixels.clear();
            h.uWidth = h.uHeight = 0;
        };
        struct stat st{};
        if (stat(sPath, &st) != 0) {
            hide();
            return;
        }
        struct timespec now{};
        clock_gettime(CLOCK_REALTIME, &now);
        const int64_t nNow = int64_t(now.tv_sec) * 1'000'000'000ll + now.tv_nsec;
        const auto fresh = [nNow](const struct stat &v) {
            const int64_t stamp = int64_t(v.st_mtim.tv_sec) * 1'000'000'000ll + v.st_mtim.tv_nsec;
            return S_ISREG(v.st_mode) && nNow - stamp <= 5'000'000'000ll;
        };
        if (!fresh(st)) {
            hide();
            return;
        }
        // Heartbeat of a previously decoded immutable image: no open, read,
        // heap allocation, memcmp or GPU upload. Holding the fd prevents ABA.
        if (h.bVisible && h.file && KfgHudSameFile(st, h.identity))
            return;
        KfgHudFile f{fopen(sPath, "rb"), &std::fclose};
        if (!f || fstat(fileno(f.get()), &st) != 0 || !fresh(st))
            return;
		uint32_t hdr[ 8 ] = {};
		bool bOk = fread( hdr, sizeof( hdr ), 1, f.get() ) == 1 && hdr[ 0 ] == k_uHudMagic && hdr[ 1 ] == 1;
		const uint64_t ulBytes = uint64_t( hdr[ 2 ] ) * hdr[ 3 ] * 4u;
		if ( bOk && ( hdr[ 2 ] == 0 || hdr[ 3 ] == 0 ) )
		{
            hide();
			return;
		}
		bOk = bOk && ulBytes <= k_uHudMaxBytes && hdr[ 2 ] <= 2048 && hdr[ 3 ] <= 2048;
		std::vector<uint8_t> px;
		if ( bOk )
		{
			px.resize( ulBytes );
			bOk = fread( px.data(), 1, ulBytes, f.get() ) == ulBytes;
		}
		if ( !bOk )
			return;
        const bool newTexture = !h.pTex || h.uWidth != hdr[2] || h.uHeight != hdr[3];
		if ( newTexture )
		{
			CVulkanTexture::createFlags flags;
			flags.bSampled = true;
			flags.bTransferDst = true;
			gamescope::OwningRc<CVulkanTexture> pTex = new CVulkanTexture();
			if ( !pTex->BInit( hdr[ 2 ], hdr[ 3 ], 1u, DRM_FORMAT_ARGB8888, flags ) )
			{
				h.bVisible = false;
				return;
			}
			h.pTex = std::move( pTex );
			h.uWidth = hdr[ 2 ];
			h.uHeight = hdr[ 3 ];
		}
        h.identity = st;
        h.file = std::move(f);
        // Python touches the file to keep an unchanged HUD alive. An identical
        // bitmap needs no GPU transfer, even if its geometry or input mode changed.
        const bool changed = newTexture || px != h.pixels;
        h.bUpload = KfgHudNeedsUpload(h.bUpload, newTexture, changed);
        if (changed) h.pixels = std::move(px);
		h.uCorner = hdr[ 4 ] <= 4u ? hdr[ 4 ] : 0u;
		h.uMargin = std::min( hdr[ 5 ], 200u );
		h.bVisible = true;
	}

	static void HudPushLayer( FrameInfo_t *pFrameInfo )
	{
		Hud_t &h = g_Hud;
		if ( g_State.bSteamUI || !pFrameInfo->layers.count() )
		{
			return;
		}
		// Placed in output pixels, from the size of the composite target.
		const FrameInfo_t::Layer_t &base = pFrameInfo->layers.get( 0 );
		const float flOutW = base.tex ? float( base.tex->width() ) / base.scale.x : 1280.0f;
		const float flOutH = base.tex ? float( base.tex->height() ) / base.scale.y : 800.0f;
		h.uOutputHeight = uint32_t( std::lround( flOutH ) );  // the HUD's size follows the screen
		if ( !h.bVisible || !h.pTex || pFrameInfo->layers.count() >= k_nMaxLayers ) {

			return;
		}
		const float flX = h.uCorner == 4u ? ( flOutW - h.uWidth ) * 0.5f : ( h.uCorner & 1u ) ? flOutW - float( h.uWidth + h.uMargin ) : float( h.uMargin );
		const float flY = h.uCorner == 4u ? ( flOutH - h.uHeight ) * 0.5f : ( h.uCorner & 2u ) ? flOutH - float( h.uHeight + h.uMargin ) : float( h.uMargin );

		FrameInfo_t::Layer_t *layer = pFrameInfo->layers.push();
		if ( !layer )
			return;
		layer->tex = h.pTex.get();
		layer->zpos = k_nHudZpos;
		layer->opacity = 1.0f;
		layer->scale = vec2_t{ 1.0f, 1.0f };
		layer->offset = vec2_t{ -flX, -flY };
		layer->filter = GamescopeUpscaleFilter::NEAREST;
		layer->blackBorder = false;
		// On an HDR output the HUD is SDR content: with colour management it is mapped to SDR
		// brightness like Steam's overlays (a scanout plane without it would show sRGB values
		// as PQ). SDR keeps the behaviour the HUD always had.
		layer->applyColorMgmt = ColorspaceIsHDR( base.colorspace ) && base.applyColorMgmt;
		layer->ctm = nullptr;
		layer->hdr_metadata_blob = nullptr;
		layer->colorspace = GAMESCOPE_APP_TEXTURE_COLORSPACE_SRGB;
		layer->eAlphaBlendingMode = ALPHA_BLENDING_MODE_COVERAGE;
	}

	static void HudRecordUpload( CVulkanCmdBuffer *pCmd )
	{
		Hud_t &h = g_Hud;
		if ( !h.bUpload || !h.pTex || h.pixels.size() != size_t( h.uWidth ) * h.uHeight * 4u )
			return;
		h.bUpload = false;
		auto [ pDst, uOffset ] = g_device.uploadBufferData( uint32_t( h.pixels.size() ) );
		memcpy( pDst, h.pixels.data(), h.pixels.size() );
		pCmd->copyBufferToImage( g_device.uploadBuffer(), uOffset, 0, h.pTex.get() );
	}


	static ShaderType ShaderFor( kfg_shader eShader )
	{
		switch ( eShader )
		{
			case KFG_SHADER_REDUCE: return SHADER_TYPE_KFG_REDUCE;
			case KFG_SHADER_ME:     return SHADER_TYPE_KFG_ME;
			case KFG_SHADER_STATS:  return SHADER_TYPE_KFG_STATS;
			case KFG_SHADER_SELECT: return SHADER_TYPE_KFG_SELECT;
			case KFG_SHADER_WARP:
			default:                return SHADER_TYPE_KFG_WARP;
		}
	}

	static uint32_t DrmFormatFor( kfg_format eFormat )
	{
		switch ( eFormat )
		{
			case KFG_FORMAT_R8:      return DRM_FORMAT_R8;
			case KFG_FORMAT_RGBA16F: return DRM_FORMAT_ABGR16161616F;
			case KFG_FORMAT_RGBA8:
			default:                 return DRM_FORMAT_ABGR8888;
		}
	}

	static gamescope::OwningRc<CVulkanTexture> CreateImage( uint32_t uWidth, uint32_t uHeight, kfg_format eFormat, bool mapped = false )
	{
		CVulkanTexture::createFlags flags;
        flags.bMappable = mapped;
		flags.bSampled = true;
		flags.bStorage = true;
		gamescope::OwningRc<CVulkanTexture> pTex = new CVulkanTexture();
		if ( !pTex->BInit( uWidth, uHeight, 1u, DrmFormatFor( eFormat ), flags ) )
			return nullptr;
		return pTex;
	}

	// Transfer function of a game layer generation and filters can take, or -1. HDR layers
	// keep their encoded values in float frames (kfg_color_format); the composite decodes
	// generated frames with the layer's own colorspace, exactly like the game's frames.
	static int SourceTransfer( const FrameInfo_t::Layer_t &layer )
	{
		if ( !layer.tex || layer.isYcbcr() )
			return -1;
		const VkFormat eFormat = layer.tex->format();
		if ( layer.colorspace == GAMESCOPE_APP_TEXTURE_COLORSPACE_HDR10_PQ )
		{
			if ( !cv_kfg_hdr )
				return -1;
			const bool bOk = eFormat == VK_FORMAT_A2R10G10B10_UNORM_PACK32 || eFormat == VK_FORMAT_A2B10G10R10_UNORM_PACK32 ||
				eFormat == VK_FORMAT_R16G16B16A16_SFLOAT;
			return bOk ? KFG_TRANSFER_PQ : -1;
		}
		if ( layer.colorspace == GAMESCOPE_APP_TEXTURE_COLORSPACE_SCRGB )
			return cv_kfg_hdr && eFormat == VK_FORMAT_R16G16B16A16_SFLOAT ? KFG_TRANSFER_SCRGB : -1;
		switch ( eFormat )
		{
			case VK_FORMAT_B8G8R8A8_UNORM:
			case VK_FORMAT_B8G8R8A8_SRGB:
			case VK_FORMAT_R8G8B8A8_UNORM:
			case VK_FORMAT_R8G8B8A8_SRGB:
			// Many games (DXVK, vkd3d-proton, native Vulkan) present 10-bit SDR swapchains. The
			// raw view samples them like the 8-bit ones; the ring keeps 8 bits per channel.
			case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
			case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
				return KFG_TRANSFER_SDR;
			default:
				return -1;
		}
	}

	static bool SupportedSource( const FrameInfo_t::Layer_t &layer )
	{
		return SourceTransfer( layer ) >= 0;
	}

	static void ReleaseImages( State_t &s )
	{
		for ( Frame_t &f : s.frames )
			f = Frame_t{};
		s.pOutput[ 0 ] = s.pOutput[ 1 ] = nullptr;
        s.pWitness=nullptr;
		s.pLastShown = nullptr;
		s.bAnalysisQueued = false;
        s.analysisFrameID = 0;
		s.uWidth = s.uHeight = 0;
	}

	static bool EnsureImages( State_t &s, uint32_t uWidth, uint32_t uHeight )
	{
		const uint32_t uAnalysisPixels = uint32_t( std::max( 0, cv_kfg_analysis_pixels.Get() ) );
		if ( s.uWidth == uWidth && s.uHeight == uHeight && s.pOutput[ 0 ] && s.uAnalysisPixels == uAnalysisPixels )
			return true;
		ReleaseImages( s );
		// The plans read the same value, so it only changes together with the images.
		kfg_analysis_pixels = uAnalysisPixels;
		s.uAnalysisPixels = uAnalysisPixels;
		uint32_t asz[ 2 ];
		kfg_analysis_size( uWidth, uHeight, asz );  // luma, flow and fields: analysis size
		for ( Frame_t &f : s.frames )
		{
			f.pColor = CreateImage( uWidth, uHeight, kfg_color_format( s.nTransfer ) );
			if ( !f.pColor )
				return false;
			for ( uint32_t l = 1; l <= KFG_LEVELS; l++ )
			{
				uint32_t sz[ 2 ];
				kfg_level_size( asz[ 0 ], asz[ 1 ], l, sz );
				f.pLuma[ l ] = CreateImage( sz[ 0 ], sz[ 1 ], KFG_FORMAT_R8 );
				if ( l >= 2 )
					f.pFlow[ l ] = CreateImage( sz[ 0 ], sz[ 1 ], KFG_FORMAT_RGBA16F );
				if ( !f.pLuma[ l ] || ( l >= 2 && !f.pFlow[ l ] ) )
					return false;
			}
			f.pStats = CreateImage(KFG_STATS_WIDTH, 1, KFG_FORMAT_RGBA16F, true);
            if (f.pStats) {
                VkImageSubresource sub{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0};
                VkSubresourceLayout layout{};
                g_device.vk.GetImageSubresourceLayout(g_device.device(), f.pStats->vkImage(), &sub, &layout);
                f.statsOffset = layout.offset;
            } else f.pStats = CreateImage( KFG_STATS_WIDTH, 1, KFG_FORMAT_RGBA16F );
			if ( !f.pStats )
				return false;
		}
		uint32_t bs[ 2 ];
		kfg_select_size( asz[ 0 ], asz[ 1 ], bs );
		for ( Frame_t &f : s.frames )
		{
			f.pPairSelect = CreateImage( bs[ 0 ], bs[ 1 ], KFG_FORMAT_RGBA16F );
			if ( !f.pPairSelect )
				return false;
		}
		s.pWitness=CreateImage(1,1,KFG_FORMAT_RGBA16F,true);
        if(s.pWitness && s.pWitness->mappedData()){
            VkImageSubresource sub{VK_IMAGE_ASPECT_COLOR_BIT,0,0};
            VkSubresourceLayout layout{};
            g_device.vk.GetImageSubresourceLayout(g_device.device(),s.pWitness->vkImage(),&sub,&layout);
            s.witnessOffset=layout.offset;
        }else s.pWitness=nullptr;
        s.pOutput[ 0 ] = CreateImage( uWidth, uHeight, kfg_color_format( s.nTransfer ) );
		s.pOutput[ 1 ] = CreateImage( uWidth, uHeight, kfg_color_format( s.nTransfer ) );
		if ( !s.pOutput[ 0 ] || !s.pOutput[ 1 ] )
			return false;
		s.uWidth = uWidth;
		s.uHeight = uHeight;
		kfg_log.infof( "ring of %u frames at %ux%u allocated (%s)", k_uRing, uWidth, uHeight, kfg_transfer_names[ s.nTransfer ] );
		return true;
	}

	static Frame_t *FindFrame( State_t &s, uint64_t ulID )
	{
		for ( Frame_t &f : s.frames )
		{
			if ( f.bValid && f.ulID == ulID )
				return &f;
		}
		return nullptr;
	}

	static uint32_t FrameIndex( State_t &s, const Frame_t *pFrame )
	{
		return uint32_t( pFrame - s.frames );
	}

	static void ResetHistory( State_t &s, const char *pszWhy )
	{
		for ( Frame_t &f : s.frames )
		{
			f.bValid = false;
            f.bAnalysisReady = false;
			f.ulPrevID = 0;
		}
		s.pLastShown = nullptr;
        s.bAnalysisQueued = false;
        s.analysisFrameID = 0;
		if ( s.bInit )
			kfg_sched_reset_history( &s.sched );
		s.ulLastCommitID = 0;
        s.forecast.reset();
        s.vec={};
        s.flAnalysisUsLast=s.predictedUsLast=0;
        s.intent.clear();
        ++s.analysisSerial;
		kfg_auto_reset_source( &s.autoc );
		kfg_log.debugf( "history reset: %s", pszWhy );
	}

	// ---------------------------------------------------------------- GPU timing

	static bool TimingInit( State_t &s )
	{
		if ( s.bQueryUnsupported )
			return false;
        if ( s.queryPool != VK_NULL_HANDLE )
            return true;

		uint32_t uFamilyCount = 0;
		g_device.vk.GetPhysicalDeviceQueueFamilyProperties( g_device.physDev(), &uFamilyCount, nullptr );
		std::vector<VkQueueFamilyProperties> families( uFamilyCount );
		g_device.vk.GetPhysicalDeviceQueueFamilyProperties( g_device.physDev(), &uFamilyCount, families.data() );
		if ( g_device.queueFamily() >= uFamilyCount || families[ g_device.queueFamily() ].timestampValidBits == 0 )
		{
			s.bQueryUnsupported = true;
			return false;
		}
		const uint32_t uBits = families[ g_device.queueFamily() ].timestampValidBits;
		s.ulValidMask = uBits >= 64 ? ~0ull : ( ( 1ull << uBits ) - 1 );

		VkPhysicalDeviceProperties props;
		g_device.vk.GetPhysicalDeviceProperties( g_device.physDev(), &props );
		s.flPeriodNs = props.limits.timestampPeriod;

		VkQueryPoolCreateInfo createInfo =
		{
			.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
			.queryType = VK_QUERY_TYPE_TIMESTAMP,
			.queryCount = k_uTimingSlots * k_uTimingQueries,
		};
		if ( g_device.vk.CreateQueryPool( g_device.device(), &createInfo, nullptr, &s.queryPool ) != VK_SUCCESS )
		{
			s.bQueryUnsupported = true;
			return false;
		}
		createInfo.queryCount = k_uAnalysisSlots * 2;
		if ( g_device.vk.CreateQueryPool( g_device.device(), &createInfo, nullptr, &s.analysisPool ) != VK_SUCCESS )
			s.analysisPool = VK_NULL_HANDLE;  // composite timing still works
		return true;
	}

	// GPU time of one pair's analysis: part 1 plus part 2.
	static void AnalysisTimingDrain( State_t &s )
	{
		while ( !s.pendingAnalysis.empty() )
		{
			const auto [ uSlot, serial, first, last, pair ] = s.pendingAnalysis.front();
			uint64_t ulResults[ 4 ] = {};
			VkResult res = g_device.vk.GetQueryPoolResults( g_device.device(), s.analysisPool, uSlot * 2, 2,
				sizeof( ulResults ), ulResults, 2 * sizeof( uint64_t ), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT );
            if (res != VK_SUCCESS && res != VK_NOT_READY) {
                // Keep the pool alive for any in-flight GPU commands; never
                // recycle its slots after an unexpected driver failure.
                s.analysisTimingFailed = true;
                s.pendingAnalysis.clear();
                s.analysisTiming = {};
                kfg_log.errorf("analysis timestamp query failed: %d", int(res));
                return;
            }
			if ( res == VK_NOT_READY || !ulResults[ 1 ] || !ulResults[ 3 ] )
				return;
			s.pendingAnalysis.pop_front();
			const double flUs = double( ( ulResults[ 2 ] - ulResults[ 0 ] ) & s.ulValidMask ) * s.flPeriodNs / 1000.0;
            if (auto total = s.analysisTiming.sample(serial, first, last, pair, flUs)) {
                s.flAnalysisUsLast = *total;
                if (serial == s.analysisSerial) s.forecast.sample(*total, s.ulGridPeriod);
                s.flAnalysisUsSum += *total;
                s.ulAnalysisPairs++;
            }
		}
	}

	static void TimingDrain( State_t &s )
	{
		while ( !s.pendingQueries.empty() )
		{
			const auto [uSlot,prediction,current] = s.pendingQueries.front();
			// {value, available} for generation start and end.
			uint64_t ulResults[ 2 * k_uTimingQueries ] = {};
			VkResult res = g_device.vk.GetQueryPoolResults( g_device.device(), s.queryPool, uSlot * k_uTimingQueries, k_uTimingQueries,
				sizeof( ulResults ), ulResults, 2 * sizeof( uint64_t ), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT );
            if (res != VK_SUCCESS && res != VK_NOT_READY) {
                s.bQueryUnsupported = true;
                s.pendingQueries.clear();
                kfg_log.errorf("composite timestamp query failed: %d", int(res));
                return;
            }
			if ( res == VK_NOT_READY ) return;
            for (uint32_t i=0; i<k_uTimingQueries; ++i)
                if (!ulResults[2*i+1]) return;
			s.pendingQueries.pop_front();
			const uint64_t ulTicks = ( ulResults[ 2 ] - ulResults[ 0 ] ) & s.ulValidMask;
			const double flUs = double( ulTicks ) * s.flPeriodNs / 1000.0;
			if (prediction) {
                ++s.predictedSamples;
                s.predictedUsSum += flUs;
                s.predictedUsLast = flUs;
                s.forecast.cost(current,flUs,s.ulGridPeriod);
                s.forecast.warpSample(flUs,s.ulGridPeriod);
            }
            s.flGpuUsLast = flUs;
			s.flGpuUsMax = std::max( s.flGpuUsMax, flUs );
			s.flGpuUsSum += flUs;
			s.ulGpuSamples++;
			if ( flUs > double( cv_kfg_budget_us.Get() ) )
				s.ulOverBudget++;
		}
	}

	// ---------------------------------------------------------------- recording

	struct Resolve_t
	{
		State_t *s;
		gamescope::Rc<CVulkanTexture> pSourceColor;  // KFG_ROLE_COLOR of the frame being copied
		uint32_t uOutput;
	};

	static CVulkanTexture *ResolveRef( Resolve_t &r, kfg_image_ref ref )
	{
		State_t &s = *r.s;
		switch ( ref.role )
		{
			case KFG_ROLE_COLOR:  return s.frames[ ref.ring ].pColor.get();
			case KFG_ROLE_LUMA:   return s.frames[ ref.ring ].pLuma[ ref.level ].get();
			case KFG_ROLE_FLOW:   return s.frames[ ref.ring ].pFlow[ ref.level ].get();
			case KFG_ROLE_STATS:  return s.frames[ ref.ring ].pStats.get();
			case KFG_ROLE_SELECT: return nullptr; // interpolation scratch is never allocated
			case KFG_ROLE_PAIR_SELECT: return s.frames[ ref.ring ].pPairSelect.get();
			case KFG_ROLE_OUTPUT: return s.pOutput[ r.uOutput ].get();
			default:              return nullptr;
		}
	}

	static void RecordPlan( CVulkanCmdBuffer *pCmd, const kfg_plan &plan, Resolve_t &r, uint32_t uFirst = 0, uint32_t uEnd = ~0u )
	{
        KfgPlanBindings<CVulkanTexture, KFG_MAX_SLOTS> bindings;
		for ( uint32_t i = uFirst; i < std::min( plan.n, uEnd ); i++ )
		{
			const kfg_pass &pass = plan.pass[ i ];
            // KFG uses constant ID 0 as a variant key, never for compositing.
            // Match the precompiled 1..7 layer keys and blur_layers=1.
            const auto shader=ShaderFor(pass.shader);
            if(pass.shader==KFG_SHADER_WARP)
                pCmd->bindPipeline(g_device.pipeline(shader,kfg_warp_variant(&pass.params),0,1));
            else if(pass.shader==KFG_SHADER_SELECT)
                pCmd->bindPipeline(g_device.pipeline(shader,(pass.params.flags&KFG_FLAG_PAIR)?2:1,0,1));
            else
                pCmd->bindPipeline(g_device.pipeline(shader));
            bindings.bind(pCmd, pass.nearest_mask, [&](uint32_t slot) {
                return slot < pass.nslots ? ResolveRef(r, pass.slots[slot]) : nullptr;
            });
			pCmd->bindTarget( ResolveRef( r, pass.dst ) );
			UploadParams( pCmd, pass.params );
			pCmd->dispatch( pass.groups[ 0 ], pass.groups[ 1 ] );
		}
	}

	static void RecordCopy( CVulkanCmdBuffer *pCmd, gamescope::Rc<CVulkanTexture> pSrc, CVulkanTexture *pDst )
	{
		kfg_params p = {};
		p.dst_size[ 0 ] = int32_t( pDst->width() );
		p.dst_size[ 1 ] = int32_t( pDst->height() );
		p.src_size[ 0 ] = p.dst_size[ 0 ];
		p.src_size[ 1 ] = p.dst_size[ 1 ];
		pCmd->bindPipeline( g_device.pipeline( SHADER_TYPE_KFG_COPY ) );
		pCmd->bindTexture( 0, std::move( pSrc ) );
		// Gamescope's naming is inverted: setTextureSrgb( true ) binds the UNORM view
		// ("srgbView", the raw encoded values) and false the _SRGB view, which decodes
		// to linear. The ring must keep the raw values: the composite reuses the game
		// layer's colorspace and decodes them itself. With false the ring held linear
		// values that got decoded twice (dark, high contrast, flicker against
		// passthrough frames; seen on the Deck).
		pCmd->setTextureSrgb( 0, true );
		pCmd->setSamplerNearest( 0, true );
		pCmd->setSamplerUnnormalized( 0, false );
		for ( uint32_t slot = 1; slot < KFG_MAX_SLOTS; slot++ )
			pCmd->bindTexture( slot, nullptr );
		pCmd->bindTarget( pDst );
		UploadParams( pCmd, p );
		pCmd->dispatch( kfg_div_up( pDst->width(), 8 ), kfg_div_up( pDst->height(), 8 ) );
	}

	// Writes from earlier composites (ring frames, analysis) become visible to this one.
	// Gamescope's per-command-buffer tracking only emits barriers for images written
	// in the same command buffer.
	static void RecordHistoryBarrier( CVulkanCmdBuffer *pCmd )
	{
		VkMemoryBarrier barrier =
		{
			.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
			.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
			.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
		};
		g_device.vk.CmdPipelineBarrier( pCmd->rawBuffer(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			0, 1, &barrier, 0, nullptr, 0, nullptr );
	}

	static void WriteStatus( State_t &s, uint64_t ulNow )
	{
		if ( ulNow - s.ulLastStatusNs < 1'000'000'000ull )
			return;
		s.ulLastStatusNs = ulNow;

		std::string sPath = CvarCopy( g_sStatusPath );
		if ( sPath.empty() )
		{
			const char *pszRuntime = getenv( "XDG_RUNTIME_DIR" );
			if ( !pszRuntime )
				return;
			sPath = std::string( pszRuntime ) + "/kedavra-status.json";
		}
		const std::string sTmp = sPath + ".tmp";
		FILE *f = fopen( sTmp.c_str(), "w" );
		if ( !f )
			return;
		const kfg_sched &q = s.sched;

        VectorFlips vf;
        uint64_t flips, realFlips, genFlips, repeatFlips, unknownFlips, missedFlips, unevenFlips, cutFlips, onTime, displayNs;
		{
			std::scoped_lock lock( g_TraceMutex );

            flips = g_ulFlips.load(std::memory_order_relaxed);
            vf=vectorFlips;
            realFlips=flipReal.load(); genFlips=flipGen.load(); repeatFlips=flipRepeat.load();
            unknownFlips=flipUnknown.load(); missedFlips=flipMissed.load();
            unevenFlips=flipUneven.load(); cutFlips=flipCut.load();
            onTime=g_onTime; displayNs=g_Display.last;
		}
		uint32_t asz[ 2 ] = { 0, 0 };
		if ( s.uWidth )
			kfg_analysis_size( s.uWidth, s.uHeight, asz );
		fprintf( f,
			" {\"lite_capable\":true,\"engine\":\"kedavra-gamescope\",\"version\":1,\"time_ns\":%" PRIu64 ",\"multiplier\":%u,\"state\":\"%s\","
			"\"refresh_ns\":%" PRIu64 ",\"width\":%u,\"height\":%u,"
			"\"paints\":%" PRIu64 ",\"applied\":%" PRIu64 ",\"bypass\":%" PRIu64 ",\"ring_miss\":%" PRIu64 ",\"unsupported\":%" PRIu64 ","
			"\"sources\":%" PRIu64 ",\"real\":%" PRIu64 ",\"gen\":%" PRIu64 ",\"repeat\":%" PRIu64 ",\"skip\":%" PRIu64 ",\"resync\":%" PRIu64 ",\"degrade\":%" PRIu64 ",\"catchup\":%" PRIu64 ","
			"\"gpu_us_last\":%.1f,\"gpu_us_max\":%.1f,\"gpu_us_avg\":%.1f,\"over_budget\":%" PRIu64 ",\"timestamps\":%s,"
			"\"flips\":%" PRIu64 ",\"base_fps\":%d,\"unsupported_format\":%d,\"unsupported_colorspace\":%d,\"last_source_ns\":%" PRIu64 ",\"auto\":%s,\"auto_switches\":%" PRIu64 ",\"source_late\":%" PRIu64 ",\"cap_fps\":%d,\"steam_ui\":%s,\"app_id\":%u,"
			"\"last_problem\":\"%s\","
			"\"policy\":%d,\"req_multiplier\":%d,\"req_base_fps\":%d,\"req_auto_floor\":%d,\"auto_floor\":%u,"
			"\"gpu_analysis_us_last\":%.1f,\"gpu_analysis_us_avg\":%.1f,\"analysis_pairs\":%" PRIu64 ","
			"\"analysis_before_wait\":%" PRIu64 ",\"analysis_after_present\":%" PRIu64 ",\"analysis_head_start_us_avg\":%.1f,"
			"\"hdr_enabled\":%s,\"transfer\":\"%s\","
			"\"analysis_width\":%u,\"analysis_height\":%u,\"vrr_held\":%s,\"output_height\":%u",
			ulNow, s.uMultiplier, s.bInit ? kfg_state_name( q.state ) : "off",
			s.observedRefreshNs, s.uWidth, s.uHeight,
			s.ulPaints, s.ulApplied, s.ulBypass, s.ulRingMiss, s.ulUnsupported,
			s.ulSources, q.n_real, q.n_gen, q.n_repeat, q.n_skip, q.n_resync, q.n_degrade, q.n_catchup,
			s.flGpuUsLast, s.flGpuUsMax, s.ulGpuSamples ? s.flGpuUsSum / double( s.ulGpuSamples ) : 0.0, s.ulOverBudget,
			(s.queryPool != VK_NULL_HANDLE && !s.bQueryUnsupported) ? "true" : "false",
			flips, ManualBaseFPS( RefreshHz() ), s.nLayer0Format, s.nLayer0Colorspace, s.ulLastSourceNs,
			s.bAutoInit ? "true" : "false", s.autoc.n_switch, s.autoc.lates,
			s.ulGridPeriod ? SourceCapFPS( int( std::llround( 1e9 / double( s.ulGridPeriod ) ) ) ) : 0,
			s.bSteamUI ? "true" : "false", s.uPaintAppID, s.pszLastProblem,
			cv_kfg_policy.Get(), cv_kfg_multiplier.Get(), cv_kfg_base_fps.Get(), cv_kfg_auto_floor.Get(),
			s.bAutoInit ? s.autoc.levels[0] : 0u,
			s.flAnalysisUsLast, s.ulAnalysisPairs ? s.flAnalysisUsSum / double( s.ulAnalysisPairs ) : 0.0, s.ulAnalysisPairs,
			s.analysisWindow.early, s.analysisWindow.fallback,
			s.analysisWindow.early ? double( s.analysisWindow.elapsedNs ) / ( 1000.0 * s.analysisWindow.early ) : 0.0,
			cv_kfg_hdr ? "true" : "false", kfg_transfer_names[ s.nTransfer ],
			asz[ 0 ], asz[ 1 ], s.bVRRHeld ? "true" : "false", g_Hud.uOutputHeight );
        fprintf(f, ",\"flip_real\":%" PRIu64 ",\"flip_gen\":%" PRIu64 ",\"flip_repeat\":%" PRIu64 ",\"flip_unknown\":%" PRIu64 ",\"flip_missed\":%" PRIu64 ",\"flip_uneven\":%" PRIu64 ",\"flip_cut\":%" PRIu64,
            realFlips,genFlips,repeatFlips,unknownFlips,missedFlips,unevenFlips,cutFlips);
        fprintf(f,",\"flip_ontime\":%" PRIu64 ",\"flip_ns\":%" PRIu64,onTime,displayNs);
        fprintf(f,",\"predict_us_sum\":%.1f,\"predict_us_last\":%.1f,\"predict_samples\":%" PRIu64,
            s.predictedUsSum,s.predictedUsLast,s.predictedSamples);
        fprintf(f,",\"vector_real\":%" PRIu64 ",\"vector_project\":%" PRIu64
            ",\"vector_between\":%" PRIu64 ",\"vector_hold\":%" PRIu64
            ",\"vector_fallback\":%" PRIu64 ",\"vector_retimed\":%" PRIu64
            ",\"vector_intent\":%" PRIu64 ",\"vector_miss\":%" PRIu64
            ",\"vector_mlp\":%u,\"pulse_joint_pairs\":%" PRIu64 ",\"pulse_joint_uses\":%" PRIu64,
            vf.real,vf.project,vf.between,vf.hold,vf.fallback,vf.retimed,vf.intent,vf.miss,
            s.vec.inferred,s.intent.jointPairs,s.intent.jointUses);
        const auto &fc=s.forecast;
        fprintf(f,",\"beat_gaps\":%" PRIu64 ",\"beat_repaints\":%" PRIu64 ",\"beat_late_skips\":%" PRIu64,
                s.beat.gaps,s.beat.repaints,s.beat.lateSolvesAvoided);
        fprintf(f,",\"motion_lock\":%u,\"motion_locks\":%" PRIu64 ",\"projection_checks\":%" PRIu64
            ",\"projection_misses\":%" PRIu64 ",\"pulse_lead_samples\":%" PRIu64 ",\"motion_safety\":%" PRIu64,
            fc.motion.fixed,fc.locks,fc.validated,fc.rejected,s.intent.leadSamples,fc.safetyTrips);
        fprintf(f,",\"predict_queued_bridge\":%" PRIu64 ",\"shutter_pause\":%u",fc.queuedBridges,fc.shutterPause);
        fprintf(f,",\"predict_queued_settle\":%" PRIu64,fc.queued);
        fprintf(f,",\"predict_bridge\":%" PRIu64 ",\"predict_settle\":%" PRIu64
            ",\"predict_project\":%" PRIu64 ",\"predict_duplicate\":%" PRIu64
            ",\"predict_expired\":%" PRIu64 ",\"predict_delay_slots\":%u",
            fc.bridges,fc.settles,fc.projects,fc.duplicates,fc.expired,fc.delay);
        fprintf(f, ",\"predictive\":true,\"predictive_version\":10,\"predict_late\":%" PRIu64 ",\"predict_pressure\":%" PRIu64
            ",\"predict_skipped\":%" PRIu64 ",\"predict_quiet\":%" PRIu64 ",\"predict_cut\":%" PRIu64
            ",\"predict_span\":%u,\"predict_cooldown\":%u",
            fc.late,fc.throttles,fc.skipped,fc.quiet,fc.refused,fc.span,fc.cooldown);
        fprintf(f,",\"predict_current_pair\":%" PRIu64,s.reassessed);
        fprintf(f,",\"pulse_turns\":%" PRIu64 ",\"input_source\":\"%s\",\"input_confidence\":%d,"
            "\"input_pairs\":%u,\"input_retimed\":%" PRIu64 ",\"input_braked\":%" PRIu64,
            s.intent.turns,KfgPad::label(s.pad.status),
            int(100*s.intent.use.confidence),s.intent.trained,s.intent.retimed,s.intent.braked);
        fprintf(f, "}\n");
		fclose( f );
		rename( sTmp.c_str(), sPath.c_str() );
	}

	// ---------------------------------------------------------------- entry points

	static int RefreshHz()
	{
		return g_State.ulGridPeriod ? int( std::llround( 1e9 / double( g_State.ulGridPeriod ) ) ) : 90;
	}

	// Fixed base cap from kfg_base_fps (Custom), clamped to what generation can fill; 0 = none.
	static int ManualBaseFPS( int nRefreshHz )
	{
		const int nBase = cv_kfg_base_fps.Get();
		if ( cv_kfg_multiplier.Get() == 0 || nBase <= 0 || nRefreshHz <= 0 )
			return 0;
		const int nMin = ( nRefreshHz + int( KFG_MAX_MULTIPLIER ) - 1 ) / int( KFG_MAX_MULTIPLIER );
		return std::clamp( nBase, std::max( 20, nMin ), nRefreshHz );
	}

	// Base cap in force: Custom's, else the one Auto picked from the game's frame rate.
	static int BaseCapFPS( int nRefreshHz )
	{
		if ( const int nBase = ManualBaseFPS( nRefreshHz ) )
			return nBase;
		if ( cv_kfg_multiplier.Get() == 1 && g_State.bAutoInit && nRefreshHz > 0 )
			return std::min( int( g_State.autoc.cap ), nRefreshHz );
		return 0;
	}

	static uint32_t RequestedMultiplier()
	{
		const int n = cv_kfg_multiplier.Get();
		const int nHz = RefreshHz();
		if ( const int nBase = BaseCapFPS( nHz ) )
		{
			// Longest source interval in vblanks: 40 at 90 Hz alternates 2 and 3, so 3. A cap
			// at the refresh rate needs no generation.
			return nBase >= nHz ? 1u : uint32_t( ( nHz + nBase - 1 ) / nBase );
		}
		if ( n == 1 )
			return g_State.bAutoInit ? g_State.autoc.mult : 3u;
		return ( n == 2 || n == 3 ) ? uint32_t( n ) : 1u;
	}

	int SourceCapFPS( int nRefreshHz )
	{
		if ( const int nBase = BaseCapFPS( nRefreshHz ) )
			return nBase < nRefreshHz ? nBase : 0;
		const uint32_t uMult = RequestedMultiplier();
		if ( uMult <= 1 || nRefreshHz <= 0 )
			return 0;
		return nRefreshHz / int( uMult );
	}

	bool WantsEveryVBlank()
	{
		return RequestedMultiplier() > 1 || (g_State.bInit && g_State.sched.state != KFG_STATE_OFF);
	}
	bool WantsComposite()
	{
		return WantsEveryVBlank() || (!g_State.bSteamUI && g_Hud.bVisible && g_Hud.bUpload);
	}

	void OnPaint( FrameInfo_t *pFrameInfo, uint64_t ulBaseCommitID, uint32_t uAppID, uint64_t ulTargetVBlankNs, uint64_t ulRefreshCycleNs )
	{
		State_t &s = g_State;
		const uint64_t ulNow = get_time_in_nanos();
		s.bPending = false;
		s.bApplied = false;
		s.bGenerateRecorded = false;
        s.cutRepeat = s.unverified = s.checkChange = false;

		// Generation needs a fixed vblank grid. Adaptive sync stays off for as long as a
		// generation mode is selected, not per game or menu: each switch is a modeset (a black
		// screen on many TVs). Mode Off gives it back.
		s.bVRRHeld = cv_kfg_hold_vrr && cv_kfg_multiplier.Get() != 0 && pFrameInfo->allowVRR;
		if ( s.bVRRHeld )
			pFrameInfo->allowVRR = false;

		s.uPaintAppID = uAppID;

		// The game's own frame rate is counted whether generation is on or not: the HUD and
		// the plugin must show what the game really delivers, not the display's flip rate
		// (the Steam menu alone repaints at the refresh rate).
		s.bNewSource = false;
		// The Steam client is exempt from the frame limiter and repaints at the refresh rate
		// while its own UI is the base plane: those commits are not game frames, and frames
		// generated over them would be wrong. The game's state (app id, Auto) is kept for
		// when it comes back.
		constexpr uint32_t k_uSteamAppID = 769;
		const bool bSteamUI = uAppID == k_uSteamAppID;
		if ( bSteamUI != s.bSteamUI )
		{
			s.bSteamUI = bSteamUI;
			if ( bSteamUI )
				ResetHistory( s, "steam ui" );
		}
		// Count native commits independently of generation history.
        if (s.nativeCadence.observe(uAppID, ulBaseCommitID, ulNow, bSteamUI))
            ++s.ulSources;
        s.ulLastSourceNs = s.nativeCadence.lastNs;
        if (ulRefreshCycleNs) s.observedRefreshNs = ulRefreshCycleNs;
        // Status is published in OnPresented, after the final composite.
		HudPoll( ulNow );
		HudPushLayer( pFrameInfo );
		const uint32_t uMult = RequestedMultiplier();
        const bool padEnabled=uAppID && !bSteamUI && uMult>1 && ulBaseCommitID;
        s.pad.enable(padEnabled);
        if(!padEnabled)s.intent.clear();
        if ( bSteamUI ) { s.beat.suspend(); return; }
        if(uMult==1&&!s.bInit&&s.uWidth) ReleaseImages(s);
		if ( !s.bInit )
		{
			if ( uMult == 1 )
				return;
			kfg_sched_config cfg = kfg_sched_default_config( uMult );
			kfg_sched_init( &s.sched, &cfg );
			s.uMultiplier = uMult;
			s.bInit = true;
		}
		if ( uMult != s.uMultiplier )
		{
			kfg_sched_set_multiplier( &s.sched, uMult );
            ResetHistory(s, "multiplier");
            if (uMult == 1) s.sched.state = KFG_STATE_OFF;
			s.uMultiplier = uMult;
			kfg_log.infof( "multiplier %u", uMult );
		}
		if ( uMult == 1 && s.sched.state == KFG_STATE_OFF )
		{
			// Fully off: drop the ring so an idle feature costs no memory.
            s.beat.suspend();
			if ( s.uWidth )
				ReleaseImages( s );
			return;
		}

		if ( !pFrameInfo->layers.count() || !SupportedSource( pFrameInfo->layers.get( 0 ) ) )
		{
            s.beat.suspend();
            s.ulUnsupported++;
			s.pszLastProblem = "unsupported_layer0";
			if ( pFrameInfo->layers.count() && pFrameInfo->layers.get( 0 ).tex )
			{
				s.nLayer0Format = int( pFrameInfo->layers.get( 0 ).tex->format() );
				s.nLayer0Colorspace = int( pFrameInfo->layers.get( 0 ).colorspace );
			}
			ResetHistory( s, "unsupported layer 0" );
			return;
		}

		// Vblank index of this paint.
		// A missing period sample must not switch a 59.94/60 Hz panel
        // to the hybrid clock. Wait for the first measured period.
        const uint64_t ulPeriod = ulRefreshCycleNs ? ulRefreshCycleNs : s.ulGridPeriod;
        if(!ulPeriod)return;
		if ( KfgBeat::changed(s.ulGridPeriod,ulPeriod) )
        {
            s.ulGridPeriod=ulPeriod;
            s.bAutoInit=false;
            ResetHistory(s, "refresh change");
        }
        const int64_t nVBlank=s.beat.observe(ulTargetVBlankNs,s.ulGridPeriod);

        if ( cv_kfg_multiplier.Get() == 1 && !ManualBaseFPS( RefreshHz() ) )
		{
			const int nFloor = std::max( 0, cv_kfg_auto_floor.Get() );
			if ( s.bAutoInit && nFloor != s.nAutoFloor )
				s.bAutoInit = false;  // a new floor rebuilds the cap steps
			if ( !s.bAutoInit )
			{
				kfg_auto_init_floor( &s.autoc, uint32_t( std::llround( 1e9 / double( ulPeriod ) ) ), uint32_t( nFloor ) );
				s.nAutoFloor = nFloor;
				s.bAutoInit = true;
			}
			const uint32_t uWas = s.autoc.cap;
			kfg_auto_step( &s.autoc, nVBlank );
			if ( s.autoc.cap != uWas )
				kfg_log.infof( "auto: cap %u fps (median %.1f)", s.autoc.cap, kfg_auto_median( &s.autoc ) );
		}
		else
			s.bAutoInit = false;

		if ( uAppID != s.uLastAppID )
		{
			s.uLastAppID = uAppID;
            s.intent.jointUses=s.intent.jointPairs=0;
            s.intent.turns=s.intent.braked=s.intent.retimed=s.intent.leadSamples=0;
            s.forecast.locks=s.forecast.validated=s.forecast.rejected=s.forecast.safetyTrips=0;
			s.bAutoInit = false;  // a new game starts Auto from scratch, without the old one's history
			ResetHistory( s, "focus change" );
		}

		const FrameInfo_t::Layer_t &layer0 = pFrameInfo->layers.get( 0 );
		const int nTransfer = SourceTransfer( layer0 );
		if ( nTransfer != s.nTransfer )
		{
			// SDR <-> HDR (the game or Steam switched HDR): frames of the old encoding must
			// not be blended with the new one, and the ring changes format.
			ResetHistory( s, "transfer change" );
			ReleaseImages( s );
			s.nTransfer = nTransfer;
		}
		if ( layer0.tex->width() != s.uWidth || layer0.tex->height() != s.uHeight ||
             s.uAnalysisPixels != uint32_t(std::max(0, cv_kfg_analysis_pixels.Get())) )
		{
			ResetHistory( s, "size change" );
			if ( !EnsureImages( s, layer0.tex->width(), layer0.tex->height() ) )
			{
				s.pszLastProblem = "allocation_failed";
				ReleaseImages( s );
				return;
			}
		}

        if (!ulBaseCommitID) {
            if (s.forecast.id) ResetHistory(s,"empty source");
            return;
        }
        if(padEnabled && !KfgForecast::interpolateOnly(RefreshHz()))s.pad.sample(s.intent,ulNow);
        s.bNewSource = ulBaseCommitID != s.ulLastCommitID;
        if (s.bNewSource && s.bAutoInit)
            kfg_auto_on_latch(&s.autoc, nVBlank);
        s.sched.state = KFG_STATE_ACTIVE;
        s.pending = {};
        s.pending.state = KFG_STATE_ACTIVE;
		s.ulPendingID = ulBaseCommitID;
		s.nPendingVBlank = nVBlank;
		s.bPending = true;
		s.ulPaints++;

		// The composite must run: generated content never matches a held commit.
		pFrameInfo->bRepeatFrame = false;
	}

    // Analysis writes become inspectable only after timeline completion and
    // the existing shader->host barrier. Never wait here.
    static KfgForecast::Pair Motion(Frame_t *end, bool needTurn, unsigned span)
    {
        KfgForecast::Pair info;
        if(!end || !end->ulPrevID)return info;
        info.valid=true;
        info.seq=end->bAnalysisReady ? end->analysisSeq : 0;
        info.completed=info.seq?g_device.completedSeqNo():0;
        info.mapped=end->pStats->mappedData()!=nullptr;
        if(info.ready()){
            uint16_t half[4]={};
            std::memcpy(half,end->pStats->mappedData()+end->statsOffset,sizeof half);
            info.cut=half[0]==0x3c00;
            info.quiet=half[3]==0;
            // The perspective fit lives in texel 5 of this completed
            // linear RGBA16F row. Magnitude bits sort exactly for
            // finite binary16 values. Require at least 2 px on one axis.
            if(needTurn && !info.cut && !info.quiet){
                static_assert(KFG_STATS_WIDTH>=6);
                uint16_t lens[2];
                std::memcpy(lens,end->pStats->mappedData()+end->statsOffset+5*8,sizeof lens);
                const int magnitude=std::max(lens[0]&0x7fff,lens[1]&0x7fff);
                info.turn=magnitude>=0x4000 && magnitude<0x7c00;
                uint16_t centre[2];
                std::memcpy(centre,end->pStats->mappedData()+end->statsOffset+12,sizeof centre);
                // Magnitude bits of the centre displacement in analysis px.
                // Threshold 8 pixels per slot along either axis at 2..5 slots.
                const int speed=std::max(centre[0]&0x7fff,centre[1]&0x7fff);
                static constexpr int threshold[]={0,0,0x4c00,0x4e00,0x5000,0x5100};
                // A missing perspective fit isn't evidence of a stationary
                // camera. Keep the centre even for pure translations.
                if(speed>=0x7c00 || magnitude>=0x7c00){
                    info.turn=false;
                    info.cut=true; // discard corrupt motion before -ffast-math
                    return info;
                }
                {
                    auto decode=[](uint16_t h){
                        int e=(h>>10)&31, m=(h&1023)+(e?1024:0);
                        return std::ldexp(float(h&32768?-m:m),e?e-25:-24);
                    };
                    info.x=decode(centre[0]);info.y=decode(centre[1]);
                    info.lx=decode(lens[0]);info.ly=decode(lens[1]);
                    uint16_t axis[4];
                    std::memcpy(axis,end->pStats->mappedData()+end->statsOffset+24,sizeof axis);
                    if((axis[0]&0x7fff)<0x7c00 && (axis[2]&0x7fff)<0x7c00){
                        info.zoom=decode(axis[0]);info.spin=decode(axis[2]);
                    }
                }
                info.fast=span>=2 && span<=5 && speed>=threshold[span] && speed<0x7c00;
            }
        }
        return info;
    }

    // One small GPU witness, read after DRMBackend's existing vulkan_wait.
    // Has the synthesized image changed since scanout? Is it merely a copy
    // of the endpoint? No full-frame readback and no extra host wait.
    static void CheckChange(CVulkanCmdBuffer *cmd,State_t &s,CVulkanTexture *result,CVulkanTexture *endpoint,CVulkanTexture *origin)
    {
        if(!s.pWitness || !s.pLastShown){
            s.unverified=true;
            return;
        }
        kfg_params p{};
        p.flags=KFG_FLAG_WITNESS;
        p.full_size[0]=int(s.uWidth);p.full_size[1]=int(s.uHeight);
        p.dst_size[0]=p.dst_size[1]=1;
        cmd->bindPipeline(g_device.pipeline(ShaderFor(KFG_SHADER_STATS)));
        for(unsigned i=0;i<KFG_MAX_SLOTS;i++){
            cmd->bindTexture(i,i==0?result:i==1?s.pLastShown.get():i==2?endpoint:i==3?origin:nullptr);
            if(i<4){
                cmd->setTextureSrgb(i,true);
                cmd->setSamplerNearest(i,true);
                cmd->setSamplerUnnormalized(i,false);
            }
        }
        cmd->bindTarget(s.pWitness.get());
        UploadParams(cmd,p);
        cmd->dispatch(1,1);
        VkMemoryBarrier toHost{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        toHost.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
        toHost.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        g_device.vk.CmdPipelineBarrier(cmd->rawBuffer(),VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_HOST_BIT,0,1,&toHost,0,nullptr,0,nullptr);
        s.checkChange=true;
    }

    // Inspect only the two motion texels of a *completed* real analysis.
    // These are in the same coherent, host-visible row as the cut decision.
    static void ObserveCamera(KfgIntent &intent, Frame_t *end, const KfgForecast::Pair &pair)
    {
        if(!intent.count || !end || !pair.ready() || !end->ulIntervalNs ||
           end->ulLatchNs<=intent.lastPair)return;
        if(pair.cut){intent.clear();return;}
        uint16_t half[6];
        auto *row=end->pStats->mappedData()+end->statsOffset;
        std::memcpy(half,row+12,4); // global.zw (backward camera displacement)
        std::memcpy(half+2,row+40,4); // lens.xy
        std::memcpy(half+4,row+8,4); // global.xy (forward camera displacement)
        float v[6];
        for(unsigned i=0;i<6;i++){
            // Reject nonfinite metadata before -ffast-math can assume it finite.
            unsigned e=(half[i]>>10)&31;
            if(e==31){intent.clear();return;}
            int m=int(half[i]&1023)+(e?1024:0);
            v[i]=std::ldexp(float(half[i]&32768?-m:m),int(e?e:1)-25);
        }
        intent.observe(end->ulLatchNs-end->ulIntervalNs,end->ulLatchNs,v[0],v[1],v[2],v[3],false,pair.quiet,v[4],v[5],pair.zoom,pair.spin);
    }

    static void RecordGenerate(CVulkanCmdBuffer *cmd,State_t &s,FrameInfo_t::Layer_t &layer0)
    {
        using Phase=KfgForecast::Phase;
        RecordHistoryBarrier(cmd);
        Resolve_t r={&s,layer0.tex,s.uNextOutput};
        auto &fc=s.forecast;
        const unsigned hz=unsigned(std::llround(1e9/double(s.ulGridPeriod)));
        const unsigned cap=unsigned(std::max(1,SourceCapFPS(int(hz))));
        const auto slot=s.nPendingVBlank;
        auto *end=FindFrame(s,fc.id);
        auto *start=end?FindFrame(s,end->ulPrevID):nullptr;
        // Arrival and exposure need the same completed turn evidence
        // as a missed deadline, including after a short on-time pair.
        const bool pairOnly=KfgForecast::interpolateOnly(hz);
        const bool needTurn=KfgForecast::tracks(hz,cap);
        const bool vectorMode=KfgVector::enabled(hz,cap) && s.nTransfer==KFG_TRANSFER_SDR;
        s.vec.live=false;
        const auto prior=start?Motion(end,needTurn,fc.span):KfgForecast::Pair{};
        if(slot>fc.last)fc.displayPressure(flipUneven.load(std::memory_order_relaxed));
        const bool regularExposure=fc.aperture(prior,hz);
        const unsigned priorSpan=fc.span;
        if(!pairOnly && !fc.cooldown)ObserveCamera(s.intent,end,prior);
        else s.intent.clear();
        // The extra selection must fit *before* presentation. Start
        // with ordinary bridges. Missing timestamp support, pressure or
        // a missed flip disables this optional route. Its entire prefix
        // is charged by TimingDrain to the real presentation workload.
        const bool timed=s.queryPool && s.analysisPool && !s.bQueryUnsupported &&
            !s.analysisTimingFailed && s.pendingQueries.size()<k_uTimingSlots &&
            s.pendingAnalysis.size()<k_uAnalysisSlots;
        const bool budget=timed && fc.headroom(s.flAnalysisUsLast,s.predictedUsLast,s.ulGridPeriod);
        // Require timestamp headroom to substitute a warp for an endpoint.
        // Once acquired, release on the existing pressure hysteresis.
        const bool retime=needTurn && s.nTransfer==KFG_TRANSFER_SDR && timed &&
            (budget || (fc.media.active && !fc.fieldPause));
        bool freshField=false;
        KfgForecast::Step step{Phase::Repeat};
        if(s.bNewSource){
            Frame_t &cur=s.frames[s.uNextFrame];
            s.uNextFrame=(s.uNextFrame+1)%k_uRing;
            bool adjacent=end && end!=&cur && end->bAnalysisReady && end->analysisSeq;
            if(!vectorMode && budget && adjacent && fc.currentPair(slot,cap,hz,prior)){
                freshField=s.beat.fits(get_time_in_nanos(),s.flAnalysisUsLast,s.predictedUsLast,fc.lastCurrent);
                if(!freshField)++s.beat.lateSolvesAvoided;
            }
            auto trust=prior;
            // Never reuse a cut's vectors. Independently validate the
            // NEXT interval, which can be continuous after a flash.
            if(freshField)trust.cut=false;
            if(vectorMode){
                bool room=budget && s.beat.fits(get_time_in_nanos(),s.flAnalysisUsLast,s.predictedUsLast,fc.lastCurrent);
                if(budget && !room)++s.beat.lateSolvesAvoided;
                step=s.vec.plan(fc,slot,s.ulPendingID,hz,true,adjacent,prior,room,freshField);
            }else step=fc.arrive(s.ulPendingID,slot,cap,hz,adjacent,trust,freshField);
            // Timing evidence comes from completed real images. A new
            // spatial solve must not erase the locked source clock.
            step=fc.align(step,prior,true,retime && (vectorMode || !freshField));
            freshField=freshField && step.phase==Phase::Bridge;
            s.ulLastCommitID=s.ulPendingID;
            RecordCopy(cmd,layer0.tex,cur.pColor.get());
            cur.ulLatchNs=s.ulLastSourceNs;
            cur.ulIntervalNs=adjacent && cur.ulLatchNs>end->ulLatchNs ? cur.ulLatchNs-end->ulLatchNs : 0;
            cur.ulID=s.ulPendingID;
            cur.ulPrevID=step.analyze ? end->ulID : 0;
            cur.bValid=true;
            cur.bAnalysisReady=false;
            cur.analysisSeq=0;
            start=end;
            end=&cur;
            const uint32_t fb=FrameIndex(s,end);
            const uint32_t fa=step.analyze ? FrameIndex(s,start) : fb;
            const int seed=step.analyze && start->ulPrevID && !prior.cut ? int(fa) : -1;
            kfg_tuning tune=kfg_default_tuning();
            tune.transfer=s.nTransfer;
            tune.camera_ratio=seed>=0 ? kfg_camera_ratio(priorSpan*s.ulGridPeriod,fc.span*s.ulGridPeriod) : 0.f;
            tune.camera_ratio=step.analysisRatio(tune.camera_ratio,fc.media.corrected);
            if(pairOnly){
                static_assert(k_uRing==3);
                kfg_interpolate_analyze(&s.analysisPlan,s.uWidth,s.uHeight,fa,fb,
                                         (fb+1)%k_uRing,step.analyze,seed,&tune);
            }else{
                kfg_predict_analyze(&s.analysisPlan,s.uWidth,s.uHeight,fa,fb,step.analyze,seed,&tune);
                if(step.analyze && (fc.shutterPause || fc.cooldown || fc.slow || fc.slowWarp || fc.misses))
                    s.analysisPlan.pass[s.analysisPlan.n-2].params.flags&=~KFG_FLAG_ORACLE;
            }
            s.bAnalysisQueued=true;
            s.analysisFrameID=end->ulID;
            ++s.analysisSerial;
            s.analysisHasPair=step.analyze;
            s.uAnalysisNext=0;
        }else{
            step=vectorMode?s.vec.plan(fc,slot,s.ulPendingID,hz,false,false,prior,false,freshField):
                            fc.held(s.ulPendingID,slot,cap,hz,prior);
            step=fc.align(step,prior,false,retime);
        }

        const bool expose=!pairOnly && fc.displayAperture(prior,regularExposure);
        // The pad was sampled during this paint, after the last source latch.
        // Generated and real presentations share the same bounded camera time.
        const bool cameraOnly=expose && !fc.media.corrected && fc.allowLead(prior,hz) &&
            s.nTransfer==KFG_TRANSFER_SDR && !freshField &&
            (step.generated() || step.phase==Phase::Carry ||
             (step.phase==Phase::Native && !s.bNewSource));
        const float lead=s.intent.cameraLead(get_time_in_nanos(),s.ulGridPeriod,cameraOnly,fc.delay);
        auto &d=s.pending;
        d.content=slot;
        d.pos=slot*KFG_SCHED_SUB;
        if(!end || (step.generated() && !start)){
            ++s.ulRingMiss;
            return;
        }
        d.src_a=end->ulID;
        if(step.generated()){
            d.src_a=start->ulID; d.src_b=end->ulID;
            d.show=KFG_SHOW_GEN;
            float shift=0;
            if(!pairOnly && !freshField && (!fc.media.corrected || step.phase==Phase::Project) && !fc.cooldown && !fc.slow && !fc.slowWarp && !fc.misses)
                shift=s.intent.correction(start->ulLatchNs,end->ulLatchNs,
                    KfgForecast::horizon(step),step.phase==Phase::Project,fc.delay==1 && fc.span==2);
            const float joint=vectorMode && step.phase==Phase::Project?
                s.intent.projectionScale(start->ulLatchNs,end->ulLatchNs,KfgForecast::horizon(step)):1.f;
            const float timing=vectorMode?s.vec.adjust(step,shift,joint):fc.retime(step,shift);
            if(vectorMode && step.phase==Phase::Project && fc.media.corrected)
                fc.media.position=1.f+KfgForecast::horizon(step);
            d.phase_num=step.num; d.phase_den=step.den;
            const float t=float(step.num)/step.den;
            const uint32_t b=FrameIndex(s,start), c=FrameIndex(s,end);
            kfg_plan plan;
            if(pairOnly){
                // On half-rate arrivals analysis normally runs after the
                // real flip. A late pair needs its first third immediately.
                // SubmitAnalysis still publishes the completion fence and
                // host barrier, but must not overwrite this selection.
                if(step.phase==Phase::Bridge){
                    s.uAnalysisNext=s.analysisPlan.n;
                    RecordPlan(cmd,s.analysisPlan,r);
                }
                kfg_interpolate_generate(&plan,s.uWidth,s.uHeight,b,c,t,s.nTransfer);
            }else if(freshField && step.phase==Phase::Bridge){
                static_assert(k_uRing==3);
                // Run the pyramid and flow once. Keep the final velocity
                // dispatch in the original ordered post-composite job.
                s.uAnalysisNext=s.analysisPlan.n-1;
                RecordPlan(cmd,s.analysisPlan,r,0,s.uAnalysisNext);
                kfg_current_pair(&plan,s.uWidth,s.uHeight,b,c,(c+1)%k_uRing,s.nTransfer);
                // Selection stays centred, pairWarp transports that
                // field to the real bridge time, including non-midpoints.
                plan.pass[plan.n-1].params.t=t;
                ++s.reassessed;
            }else if(step.phase==Phase::Bridge)
                kfg_bridge_output(&plan,s.uWidth,s.uHeight,b,c,t,step.ratio,s.nTransfer);
            else if(step.phase==Phase::Settle)
                kfg_settle_output(&plan,s.uWidth,s.uHeight,b,c,t,s.nTransfer);
            else {
                kfg_predict_output(&plan,s.uWidth,s.uHeight,b,c,t,s.nTransfer);
                plan.pass[0].params.lambda=step.ratio;
            }
            plan.pass[plan.n-1].params.cut_threshold=timing;
            plan.pass[plan.n-1].params.flags|=kfg_late_camera(lead,fc.span);
            if(expose && fc.span>=2)
                plan.pass[plan.n-1].params.radius=fc.displayTicks(fc.span,hz);
            if(fc.longPair(step,hz))
                plan.pass[plan.n-1].params.flags|=KFG_FLAG_LONG_PAIR;
            if(fc.pauseCanopy())
                plan.pass[plan.n-1].params.flags|=KFG_FLAG_CANOPY_PAUSE;
            RecordPlan(cmd,plan,r);
            auto *out=s.pOutput[s.uNextOutput].get();
            CheckChange(cmd,s,out,end->pColor.get(),start->pColor.get());
            s.pLastShown=out;
            s.uNextOutput^=1u;
            layer0.tex=s.pLastShown;
            ++s.sched.n_gen;
        }else if(step.phase==Phase::Carry){
            d.show=KFG_SHOW_REAL;
            d.src_a=start->ulID;
            s.pLastShown=start->pColor.get();
            layer0.tex=s.pLastShown;
            ++s.sched.n_real;
        }else if(step.phase==Phase::Native){
            d.show=KFG_SHOW_REAL;
            s.pLastShown=end->pColor.get();
            if(!s.bNewSource)layer0.tex=s.pLastShown;
            ++s.sched.n_real;
        }else{
            d.show=KFG_SHOW_REPEAT;
            d.reason=prior.valid && !prior.ready()?KFG_REPEAT_ME_LATE:KFG_REPEAT_CADENCE;
            s.cutRepeat=prior.cut;
            if(!s.pLastShown)return;
            layer0.tex=s.pLastShown;
            ++s.sched.n_repeat;
        }
        if(expose && (step.phase==Phase::Carry ||
                     (step.phase==Phase::Native && !s.bNewSource))){
            // Carry retires the PREVIOUS real even after this paint has
            // latched a fresh commit. Read only the completed older pair.
            auto *real=step.phase==Phase::Carry?start:end;
            auto *past=real?FindFrame(s,real->ulPrevID):nullptr;
            if(past && real){
                kfg_plan filter;
                kfg_expose_output(&filter,s.uWidth,s.uHeight,
                    FrameIndex(s,past),FrameIndex(s,real),fc.displayTicks(priorSpan,hz),s.nTransfer);
                filter.pass[0].params.flags|=kfg_late_camera(lead,priorSpan);
                RecordPlan(cmd,filter,r);
                s.pLastShown=s.pOutput[s.uNextOutput].get();
                s.uNextOutput^=1u;
                layer0.tex=s.pLastShown;
            }
        }
        s.bApplied=true;
        ++s.ulApplied;
    }

	void RecordComposite( CVulkanCmdBuffer *pCmd, FrameInfo_t *pFrameInfo )
	{
		State_t &s = g_State;
		HudRecordUpload(pCmd);
		if (!pFrameInfo->layers.count() || !s.bPending || s.bGenerateRecorded) return;
		s.bGenerateRecorded=true;
		auto &layer0=pFrameInfo->layers.get(0);
		if (!SupportedSource(layer0) || layer0.tex->width()!=s.uWidth ||
			layer0.tex->height()!=s.uHeight || SourceTransfer(layer0)!=s.nTransfer) return;
		const bool timing=TimingInit(s);
		if(timing) TimingDrain(s);
        if(s.analysisPool != VK_NULL_HANDLE && !s.analysisTimingFailed)
            AnalysisTimingDrain(s);
		std::optional<uint32_t> query;
		if(timing && !s.bQueryUnsupported && s.pendingQueries.size()<k_uTimingSlots) {
			query=s.uNextQuery;
			s.uNextQuery=(s.uNextQuery+1)%k_uTimingSlots;
			g_device.vk.CmdResetQueryPool(pCmd->rawBuffer(),s.queryPool,*query*k_uTimingQueries,k_uTimingQueries);
			g_device.vk.CmdWriteTimestamp(pCmd->rawBuffer(),VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,s.queryPool,*query*k_uTimingQueries);
		}
        const auto count=s.reassessed;
		RecordGenerate(pCmd,s,layer0);
		if(query) {
			g_device.vk.CmdWriteTimestamp(pCmd->rawBuffer(),VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,s.queryPool,*query*k_uTimingQueries+1);
			s.pendingQueries.push_back({*query,s.bApplied && s.pending.show==KFG_SHOW_GEN,count!=s.reassessed});
		}
	}

    // After composite submission, on the same queue. Forecasting checks
    // timeline completion separately and never waits on the CPU.
	static bool SubmitAnalysis( State_t &s )
	{
		if ( !s.bAnalysisQueued )
			return false;
		if ( !s.uWidth )
		{
			s.bAnalysisQueued = false;
			return false;
		}
        const uint32_t uEnd = s.analysisPlan.n;
		auto pCmd = g_device.commandBuffer();
        if (!pCmd) {
            // No submission occurred. Retain the pending plan for the next
            // paint. A newer source supersedes it and starts unpaired.
            s.pszLastProblem = "analysis_command_buffer_unavailable";
            return false;
        }
		std::optional<uint32_t> oQuery;
		if ( s.analysisPool != VK_NULL_HANDLE && !s.analysisTimingFailed )
		{
			AnalysisTimingDrain( s );
			if ( !s.analysisTimingFailed && s.pendingAnalysis.size() < k_uAnalysisSlots )
			{
				oQuery = s.uNextAnalysisQuery;
				s.uNextAnalysisQuery = ( s.uNextAnalysisQuery + 1 ) % k_uAnalysisSlots;
				g_device.vk.CmdResetQueryPool( pCmd->rawBuffer(), s.analysisPool, *oQuery * 2, 2 );
				g_device.vk.CmdWriteTimestamp( pCmd->rawBuffer(), VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, s.analysisPool, *oQuery * 2 );
			}
		}
		RecordHistoryBarrier( pCmd.get() );
		Resolve_t r = { &s, nullptr, s.uNextOutput };
		RecordPlan( pCmd.get(), s.analysisPlan, r, s.uAnalysisNext, uEnd );
		if ( oQuery )
		{
			g_device.vk.CmdWriteTimestamp( pCmd->rawBuffer(), VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s.analysisPool, *oQuery * 2 + 1 );
			s.pendingAnalysis.push_back( { *oQuery, s.analysisSerial, s.uAnalysisNext == 0, uEnd >= s.analysisPlan.n, s.analysisHasPair } );
		}
		if (uEnd >= s.analysisPlan.n) {
            VkMemoryBarrier toHost{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            toHost.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            toHost.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
            g_device.vk.CmdPipelineBarrier(pCmd->rawBuffer(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &toHost, 0, nullptr, 0, nullptr);
        }
        const uint64_t seq = g_device.submit(std::move(pCmd));
        s.uAnalysisNext = uEnd;
		if ( uEnd >= s.analysisPlan.n ) {
            if(auto *done=FindFrame(s,s.analysisFrameID)) {done->bAnalysisReady=true; done->analysisSeq=seq;}
			s.bAnalysisQueued = false;
        }
		return true;
	}

	// A successful DRM commit has already handed off the completed composite.
	// Use the page-flip wait to start the same queue work that otherwise
	// runs after Present. Do not advance the scheduler or touch the scanout.
	void BeforeFlipWait()
	{
		State_t &s = g_State;
		s.analysisWindow.beforeWait( s.bPending && s.bApplied && s.bAnalysisQueued,
			[&] { return SubmitAnalysis( s ); }, [] { return get_time_in_nanos(); } );
	}

	void OnPresented( bool bPresented )
	{
		State_t &s = g_State;
		s.analysisWindow.afterPresent( [&] { return SubmitAnalysis( s ); },
			[] { return get_time_in_nanos(); } );
		WriteStatus( s, get_time_in_nanos() );
		if ( !s.bPending )
			return;
		s.bPending = false;
		if ( !bPresented || !s.bApplied )
            ResetHistory(s,"presentation incomplete");
        if (!bPresented) return;
		const bool bBypass = !s.bApplied && s.pending.state != KFG_STATE_OFF;
		if ( bBypass )
		{
			s.ulBypass++;
			s.pszLastProblem = "composite_bypassed";
		}
	}

    // DRM Present waits for its page flip before returning. Publish the exact
    // decision before the ioctl, never enqueue it after Present returns.
    void OnDrmCommit(const void *ctx, uint64_t presentID)
    {
        State_t &s = g_State;
        std::scoped_lock lock(g_TraceMutex);
        g_InFlight.cancelContext(ctx);
        if (!s.bPending) return;
        const bool bypass = !s.bApplied && s.pending.state != KFG_STATE_OFF;
        // The pinned DRM backend waits for this composite before committing.
        // Consume once, before BeforeFlipWait can submit a new analysis.
        if (s.checkChange && !bypass) {
            uint16_t tag[4]={};
            std::memcpy(tag,s.pWitness->mappedData()+s.witnessOffset,sizeof tag);
            s.checkChange=false;
            if(tag[3]!=0x3c00) s.unverified=true;
            else if(!tag[0] || !tag[2] || (!tag[1] && !s.forecast.due)){
                s.pending.show=KFG_SHOW_REPEAT;
                --s.sched.n_gen; ++s.sched.n_repeat; ++s.forecast.duplicates;
            }else if(!tag[1]){
                // First actual display of the newest endpoint. Never charge
                // another real flip on the next slot for this same image.
                s.pending.show=KFG_SHOW_REAL;
                s.forecast.due=false;
                --s.sched.n_gen; ++s.sched.n_real;
            }
        }
        g_InFlight.put(ctx, presentID, TraceRow_t{s.nPendingVBlank,0,s.pending,
            s.cutRepeat,s.unverified,bypass,s.ulGridPeriod,s.uMultiplier,
            s.vec.live && s.bApplied,s.vec.between,s.vec.projecting,s.vec.fallback,s.vec.assisted});
    }

    void OnDrmCommitFailed(const void *ctx, uint64_t presentID)
    {
        std::scoped_lock lock(g_TraceMutex);
        g_InFlight.take(ctx,presentID);
    }

	void OnPageFlip( uint64_t ulVBlankNs, uint32_t uSequence, const void *ctx, uint64_t presentID )
	{
		std::scoped_lock lock( g_TraceMutex );
        g_ulFlips.fetch_add(1,std::memory_order_relaxed);
        auto matched = g_InFlight.take(ctx,presentID);
        if (!matched) {
            ++flipUnknown;
            g_Display={};
            return;
        }
        TraceRow_t row = *matched;
        row.ulFlipNs = ulVBlankNs;
        const auto dt=g_Display.observe(ulVBlankNs,row.ulRefreshNs,uSequence);
        flipMissed+=dt.missed;
        if(row.vectorLive){
            vectorFlips.miss+=dt.missed;
            if(row.fallback)++vectorFlips.fallback;
            if(!row.bBypass && !row.unverified){
                if(row.cutRepeat || row.decision.show==KFG_SHOW_REPEAT)++vectorFlips.hold;
                else if(row.decision.show==KFG_SHOW_REAL)++vectorFlips.real;
                else if(row.decision.show==KFG_SHOW_GEN){
                    if(row.between)++vectorFlips.between;
                    else if(row.project)++vectorFlips.project;
                    else ++vectorFlips.retimed;
                    if(row.assisted)++vectorFlips.intent;
                }
            }
        }
        if(!dt.regular)++flipUneven;
        // Count the intersection, not the smaller of two marginal
        // counters. A unique late flip and a regular repeated flip
        // must never add up to one good presentation.
        if(dt.regular && !row.cutRepeat && !row.unverified && !row.bBypass &&
           (row.decision.show==KFG_SHOW_GEN || row.decision.show==KFG_SHOW_REAL))
            ++g_onTime;
        if (row.cutRepeat) ++flipCut;
        if (row.bBypass || row.unverified) ++flipUnknown;
        else if (row.cutRepeat || row.decision.show == KFG_SHOW_REPEAT) ++flipRepeat;
        else if (row.decision.show == KFG_SHOW_GEN) ++flipGen;
        else if (row.decision.show == KFG_SHOW_REAL) ++flipReal;
        else ++flipUnknown;

	}
}
