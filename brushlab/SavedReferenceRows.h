#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace BrushSavedRows {
constexpr size_t BlockBytes = 32;
constexpr unsigned PerMoveLimit = 16;

template<size_t Bytes>
struct Equality {
    std::array<unsigned, (Bytes + BlockBytes - 1) / BlockBytes> blocks{};
    unsigned complete{};

    bool Observe(const std::array<uint8_t, Bytes>& previous,
                 const std::array<uint8_t, Bytes>& current) noexcept {
        bool same = true;
        for (size_t i = 0; i < blocks.size(); ++i) {
            const size_t offset = i * BlockBytes;
            const size_t remaining = Bytes - offset;
            const size_t count = remaining < BlockBytes ? remaining : BlockBytes;
            if (std::memcmp(previous.data() + offset, current.data() + offset, count) == 0)
                ++blocks[i];
            else
                same = false;
        }
        if (same) ++complete;
        return same;
    }
    void Write(FILE* file) const noexcept {
        std::fprintf(file, "{\"complete\":%u,\"blocks\":[", complete);
        for (size_t i = 0; i < blocks.size(); ++i)
            std::fprintf(file, "%s%u", i ? "," : "", blocks[i]);
        std::fputs("]}", file);
    }
};

struct Counts {
    unsigned checked{}, first{}, unpaired{}, pairs{};
    unsigned bothTextured{}, neitherTextured{}, textureChanges{}, identicalPayloads{};
    Equality<680> context;
    Equality<144> texture;

    bool HasRoom() const noexcept { return checked < PerMoveLimit; }

    // Both spans belong to the current batch. Only already filled arrays are read.
    template<class Saved, class Rows>
    void Observe(const Saved& saved, const Rows& rows) noexcept {
        if (!HasRoom()) return;
        ++checked;
        const size_t size = saved.size();
        if (size == 0 || rows.size() != size) { ++unpaired; return; }
        if (size == 1) { ++first; return; }
        ++pairs;
        const auto& previous = saved[size - 2];
        const auto& current = saved[size - 1];
        const bool sameContext = context.Observe(previous.bytes, current.bytes);
        const bool oldTexture = rows[size - 2].ink[3] != 0;
        const bool newTexture = rows[size - 1].ink[3] != 0;
        if (oldTexture != newTexture) {
            ++textureChanges;
            return;
        }
        if (newTexture) {
            ++bothTextured;
            const bool sameTexture = texture.Observe(previous.texture, current.texture);
            if (sameContext && sameTexture) ++identicalPayloads;
        } else {
            ++neitherTextured;
            if (sameContext) ++identicalPayloads;
        }
    }
    void Append(FILE* file) const noexcept {
        std::fprintf(file, ",\"saved_reference_rows\":{\"schema\":1,\"block_bytes\":%zu,"
            "\"limit\":%u,\"checked\":%u,\"first\":%u,\"unpaired\":%u,\"pairs\":%u,"
            "\"both_textured\":%u,\"neither_textured\":%u,\"texture_changes\":%u,"
            "\"identical_payloads\":%u,\"context\":", BlockBytes, PerMoveLimit, checked, first,
            unpaired, pairs, bothTextured, neitherTextured, textureChanges, identicalPayloads);
        context.Write(file);
        std::fputs(",\"texture\":", file);
        texture.Write(file);
        std::fputc('}', file);
    }
};
}
