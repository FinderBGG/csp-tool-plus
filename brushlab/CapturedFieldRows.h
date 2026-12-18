#pragma once
#include "CompactMappedRows.h"
#include <algorithm>
#include <stdexcept>
#include <type_traits>

namespace BrushLabRowUpload {
using Row = BrushGpuCompute::Row;

// The owner blend consumes the whole original table or just its validated common parameters.
class BlendRows {
    const Row* first_;
    size_t size_;
public:
    BlendRows(const std::vector<Row>& rows) noexcept : first_(rows.data()), size_(rows.size()) {}
    explicit BlendRows(const Row& common) noexcept : first_(&common), size_(1) {}
    bool empty() const noexcept { return !size_; }
    const Row& front() const noexcept { return *first_; }
    const Row* begin() const noexcept { return first_; }
    const Row* end() const noexcept { return size_ ? first_ + size_ : first_; }
};

class CapturedFieldRows {
public:
    struct Variable {
        uint32_t offset, count;
        int32_t x, y, origin[4], step[4];
        explicit Variable(const Row& row) noexcept
            : offset(row.geometry[0]), count(row.geometry[1]), x(row.location[0]), y(row.location[1]) {
            std::memcpy(origin,row.origin,sizeof(origin));
            std::memcpy(step,row.step,sizeof(step));
        }
        Row Restore(const Row& common) const noexcept {
            Row result = common;
            result.geometry[0] = offset;
            result.geometry[1] = count;
            result.location[0] = x;
            result.location[1] = y;
            std::memcpy(result.origin,origin,sizeof(origin));
            std::memcpy(result.step,step,sizeof(step));
            return result;
        }
    };
    static_assert(std::is_trivially_copyable_v<Variable> && sizeof(Variable) == Compact::PerRowBytes && offsetof(Variable,origin) == 16 &&
                  offsetof(Variable,step) == 32);
private:
    Row common_{};
    std::vector<Variable> variables_;
    std::vector<Row> full_;
    uint64_t coveredPixels_ = 0;
    uint32_t widestRow_ = 0;
    bool contiguous_ = true;
public:
    explicit CapturedFieldRows(const std::vector<Row>& source) {
        if (source.empty() || source.size() > 256) throw std::invalid_argument("field row count");
        if (Compact::CanPack(source)) {
            common_ = source.front();
            variables_.reserve(source.size());
            for (const auto& row : source) {
                const auto& range = variables_.emplace_back(row);
                contiguous_ = contiguous_ && range.offset == coveredPixels_ && range.count != 0;
                coveredPixels_ += range.count;
                widestRow_ = (std::max)(widestRow_, range.count);
            }
        } else {
            full_ = source;
        }
    }
    bool Shared() const noexcept { return !variables_.empty(); }
    size_t size() const noexcept { return Shared() ? variables_.size() : full_.size(); }
    const Row& front() const noexcept { return Shared() ? common_ : full_.front(); }
    Row operator[](size_t index) const noexcept {
        return Shared() ? variables_[index].Restore(common_) : full_[index];
    }
    const std::vector<Variable>& Variables() const noexcept { return variables_; }
    uint32_t CheckedSharedWidth(size_t pixelCount, uint32_t widthLimit) const {
        // At most 256 uint32_t counts fit in the uint64_t total, even on invalid input.
        if (!Shared() || !contiguous_ || widestRow_ > widthLimit || coveredPixels_ != pixelCount)
            throw std::invalid_argument("field row ranges");
        return widestRow_;
    }
    const std::vector<Row>& Full() const noexcept { return full_; }
    BlendRows ForBlend() const noexcept { return Shared() ? BlendRows(common_) : BlendRows(full_); }
    size_t CapturedBytes() const noexcept {
        return Shared() ? sizeof(Row) + variables_.size()*sizeof(Variable) : full_.size()*sizeof(Row);
    }

    // Used only if the synchronous owner needs a conventional CPU snapshot.
    std::vector<Row> RestoreShared() const {
        if (!Shared()) throw std::logic_error("shared field rows required");
        std::vector<Row> result;
        result.reserve(variables_.size());
        for (const auto& v : variables_) result.push_back(v.Restore(common_));
        return result;
    }

    uint32_t WriteMapped(void* mapped, uint32_t mixedPixels, bool compactEnabled) const noexcept {
        if (!Shared()) return Compact::WriteFull(mapped,full_,mixedPixels);
        auto* dest = static_cast<unsigned char*>(mapped);
        if (compactEnabled) {
            Compact::WriteHeader(dest,static_cast<uint32_t>(size()),mixedPixels,common_);
            std::memcpy(dest + Compact::HeaderBytes,variables_.data(),variables_.size()*sizeof(Variable));
            return Compact::Bytes(size());
        }
        // Drivers without a verified compact shader receive the same full table as before.
        for (const auto& v : variables_) {
            Row row = v.Restore(common_);
            if (&v == variables_.data() && mixedPixels) std::memcpy(&row.location[3],&mixedPixels,sizeof(mixedPixels));
            std::memcpy(dest,&row,sizeof(row));
            dest += sizeof(row);
        }
        return static_cast<uint32_t>(size()*sizeof(Row));
    }
};
}

