#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace eternal::adapter::public_terrain {
struct Bounds {
    std::int32_t dimension, x0, z0, x1, z1; // Half open; applies at every height.
    bool operator==(const Bounds&) const = default;
};

// All regions were provided by the owner and checked once against the same
// independently bound isolated save. No dimensions or positions inferred.
class Protection final {
    const std::vector<Bounds> regions_;
public:
    explicit Protection(std::vector<Bounds> regions):regions_(std::move(regions)) {}
    [[nodiscard]] bool contains(int dimension,int x,int z) const noexcept {
        return std::any_of(regions_.begin(),regions_.end(),[&](const Bounds& r) {
            return r.dimension==dimension && x>=r.x0 && x<r.x1 && z>=r.z0 && z<r.z1;
        });
    }
    [[nodiscard]] bool intersects(const Bounds& other) const noexcept {
        return std::any_of(regions_.begin(),regions_.end(),[&](const Bounds& r) {
            return r.dimension==other.dimension && r.x0<other.x1 && r.x1>other.x0 &&
                r.z0<other.z1 && r.z1>other.z0;
        });
    }
};
using Snapshot=std::shared_ptr<const Protection>;
} // namespace eternal::adapter::public_terrain
