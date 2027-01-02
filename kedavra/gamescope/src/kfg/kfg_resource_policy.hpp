// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Called only when the parsed post specification has changed.
// A prefilter changes the contents of source-ring images. Post-only changes
// are independent of motion history and must not reset it.
constexpr bool KfgPrefilterHistoryChanged(bool oldActive, bool oldAfter,
                                         bool newActive, bool newAfter) {
    return (oldActive && !oldAfter) || (newActive && !newAfter);
}

// Keep an upload that has not yet been recorded. Geometry-only changes are free.
constexpr bool KfgHudNeedsUpload(bool pending, bool newTexture, bool changed) {
    return pending || newTexture || changed;
}
