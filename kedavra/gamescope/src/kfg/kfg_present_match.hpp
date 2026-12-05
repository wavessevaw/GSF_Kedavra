// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <utility>

// Called under the same mutex by the compositor and the KMS callback.
// DRM owns three presentation contexts. Keep bounded storage and match both
// context identity and presentation number; never shift unmatched entries.
template<class Row, unsigned N=8>
struct KfgPresentMatch {
    struct Entry {
        const void *ctx = nullptr;
        uint64_t id = 0;
        std::optional<Row> row;
    };
    std::array<Entry,N> entries{};
    void cancelContext(const void *ctx) {
        for(auto &e:entries) if(e.ctx==ctx) e=Entry{};
    }
    void put(const void *ctx,uint64_t id,Row row) {
        cancelContext(ctx);
        for(auto &e:entries) if(!e.row) {
            e=Entry{ctx,id,std::move(row)};
            return;
        }
        // Fail closed on unexpected exhaustion: the callback is unknown.
    }
    std::optional<Row> take(const void *ctx,uint64_t id) {
        for(auto &e:entries) if(e.row && e.ctx==ctx && e.id==id) {
            auto result=std::move(e.row);
            e=Entry{};
            return result;
        }
        return {};
    }
};
