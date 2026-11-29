#ifndef GD_COMMON_PERF_STATS_HPP
#define GD_COMMON_PERF_STATS_HPP

// Portable helpers for performance measurement: nearest-rank percentiles and
// a fixed-bucket latency histogram (no per-sample allocation, bounded).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace gd::perf {

// Nearest-rank percentile (p in 0..100) of `samples`; reorders the vector.
// Empty input returns 0.
inline double percentile(std::vector<double>& samples, double p) {
    if (samples.empty()) return 0.0;
    p = std::clamp(p, 0.0, 100.0);
    const auto rank = static_cast<std::size_t>(std::ceil(p / 100.0 * static_cast<double>(samples.size())));
    const std::size_t index = rank == 0 ? 0 : rank - 1;
    std::nth_element(samples.begin(), samples.begin() + static_cast<std::ptrdiff_t>(index), samples.end());
    return samples[index];
}

// Millisecond histogram with power-of-two upper bounds:
// <0.5, <1, <2, <4, <8, <16, <32, >=32.
class LatencyHistogram {
public:
    static constexpr std::size_t kBuckets = 8;
    static constexpr std::array<double, kBuckets - 1> kUpperMs{0.5, 1.0, 2.0, 4.0, 8.0, 16.0, 32.0};

    void add(double ms) noexcept {
        std::size_t bucket = kBuckets - 1;
        for (std::size_t i = 0; i < kUpperMs.size(); ++i) {
            if (ms < kUpperMs[i]) {
                bucket = i;
                break;
            }
        }
        ++counts_[bucket];
        ++total_;
        max_ = std::max(max_, ms);
        sum_ += ms;
    }

    [[nodiscard]] std::uint64_t count(std::size_t bucket) const noexcept { return counts_[bucket]; }
    [[nodiscard]] std::uint64_t total() const noexcept { return total_; }
    [[nodiscard]] double max() const noexcept { return max_; }
    [[nodiscard]] double mean() const noexcept { return total_ == 0 ? 0.0 : sum_ / static_cast<double>(total_); }
    // Fraction of samples below `ms` (must be one of kUpperMs).
    [[nodiscard]] double fraction_below(double ms) const noexcept {
        if (total_ == 0) return 1.0;
        std::uint64_t below = 0;
        for (std::size_t i = 0; i < kUpperMs.size() && kUpperMs[i] <= ms; ++i) below += counts_[i];
        return static_cast<double>(below) / static_cast<double>(total_);
    }

private:
    std::array<std::uint64_t, kBuckets> counts_{};
    std::uint64_t total_ = 0;
    double max_ = 0.0;
    double sum_ = 0.0;
};

}  // namespace gd::perf

#endif
