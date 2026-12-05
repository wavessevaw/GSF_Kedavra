// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Keep an upload that has not yet been recorded. Geometry-only changes are free.
constexpr bool KfgHudNeedsUpload(bool pending, bool newTexture, bool changed) {
    return pending || newTexture || changed;
}
