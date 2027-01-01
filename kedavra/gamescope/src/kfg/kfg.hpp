// SPDX-License-Identifier: GPL-3.0-or-later
//
// KEDAVRA frame generation inside Gamescope.
//
// Gamescope owns the realtime compute queue, the vblank timer and the KMS page
// flips, so frame generation runs here instead of in the game process:
//   * only native commits feed motion history. A fresh commit can correct
//     the last prediction, with one endpoint pending for up to two ticks.
//   * held frames use the real endpoint, or a bounded interpolation within a real pair.
//   * generation is counted on matched DRM flips after a change check.
// Control: gamescopectl kfg_multiplier 0|1|2|3, kfg_base_fps,
// kfg_policy <revision>, kfg_trace <csv path>, kfg_status <json path>.
#pragma once

#include <cstdint>

struct FrameInfo_t;
struct kfg_params;
class CVulkanCmdBuffer;

namespace kfg
{
	// steamcompmgr: true while generation needs a composite on every vblank.
	// Frame limit the game gets while generation is on: refresh / multiplier, so the source
	// lands on a fixed vblank cadence without a manual FPS limit. 0 = no KEDAVRA limit.
	int SourceCapFPS( int nRefreshHz );

	bool WantsEveryVBlank();
	// DRM backend: true while every frame must go through the composite (generation or HUD upload), so it is never scanned out directly.
	bool WantsComposite();

	// steamcompmgr paint_all, before the connector presents frameInfo. Feeds the
	// scheduler with the base plane commit and the vblank this paint targets.
	void OnPaint( FrameInfo_t *pFrameInfo, uint64_t ulBaseCommitID, uint64_t ulBaseSignalNs, uint32_t uAppID, uint64_t ulTargetVBlankNs, uint64_t ulRefreshCycleNs );
	// steamcompmgr paint_all, after the present: whether it reached the backend.
	void OnPresented( bool bPresented );
	// Compositor thread only. Called after a successful physical commit,
	// immediately before the existing DRM page-flip wait.
	void BeforeFlipWait();

	// vulkan_composite, before the upscalers: records a native copy or interpolates a real pair.
	void RecordComposite( CVulkanCmdBuffer *pCmd, FrameInfo_t *pFrameInfo );

	// KMS thread: page flip completed at ulVBlankNs (kernel timestamp).
	void OnDrmCommit(const void *ctx, uint64_t presentID);
    void OnDrmCommitFailed(const void *ctx, uint64_t presentID);
    void OnPageFlip( uint64_t ulVBlankNs, uint32_t uSequence, const void *ctx, uint64_t presentID );

	// rendervulkan.cpp: uploads pass constants (CVulkanCmdBuffer::uploadConstants lives there).
	void UploadParams( CVulkanCmdBuffer *pCmd, const kfg_params &params );
}
