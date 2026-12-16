// Integer geometry shared by every brocompositor layer. All coordinates are
// physical pixels in the desktop's global coordinate space (on Windows, the
// per-monitor-DPI-aware virtual screen; on Linux, the compositor's layout
// space). The exception is macOS, whose global display space has no single
// pixel grid across mixed-scale displays: there coordinates are Quartz
// global display points (origin at the top-left of the primary display, y
// down), and MonitorSnapshot::dpi / 96 is the display's points-to-pixels
// scale. Nothing here depends on a platform.
#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>

namespace brocompositor {

namespace detail {
constexpr int32_t sat_i32(int64_t v) {
    if (v > std::numeric_limits<int32_t>::max()) return std::numeric_limits<int32_t>::max();
    if (v < std::numeric_limits<int32_t>::min()) return std::numeric_limits<int32_t>::min();
    return static_cast<int32_t>(v);
}
}  // namespace detail

enum class Edge : uint32_t { Left = 0, Top = 1, Right = 2, Bottom = 3 };

enum class Direction : uint32_t { Left = 0, Up = 1, Right = 2, Down = 3 };

struct Point {
    int32_t x = 0;
    int32_t y = 0;
    constexpr bool operator==(const Point&) const = default;
};

struct Size {
    int32_t width = 0;
    int32_t height = 0;
    constexpr bool operator==(const Size&) const = default;
    constexpr bool empty() const { return width <= 0 || height <= 0; }
};

struct Margins {
    int32_t left = 0;
    int32_t top = 0;
    int32_t right = 0;
    int32_t bottom = 0;
    constexpr bool operator==(const Margins&) const = default;
    constexpr int32_t horizontal() const { return detail::sat_i32(int64_t(left) + int64_t(right)); }
    constexpr int32_t vertical() const { return detail::sat_i32(int64_t(top) + int64_t(bottom)); }
};

struct Rect {
    int32_t x = 0;
    int32_t y = 0;
    int32_t width = 0;
    int32_t height = 0;

    constexpr bool operator==(const Rect&) const = default;

    constexpr int32_t left() const { return x; }
    constexpr int32_t top() const { return y; }
    constexpr int32_t right() const { return detail::sat_i32(int64_t(x) + int64_t(width)); }
    constexpr int32_t bottom() const { return detail::sat_i32(int64_t(y) + int64_t(height)); }
    constexpr Size size() const { return {width, height}; }
    constexpr Point center() const {
        return {detail::sat_i32(int64_t(x) + int64_t(width) / 2),
                detail::sat_i32(int64_t(y) + int64_t(height) / 2)};
    }
    constexpr bool empty() const { return width <= 0 || height <= 0; }
    constexpr int64_t area() const { return empty() ? 0 : int64_t(width) * height; }

    constexpr bool contains(Point p) const {
        return !empty() && int64_t(p.x) >= int64_t(x) && int64_t(p.x) < int64_t(x) + int64_t(width) &&
               int64_t(p.y) >= int64_t(y) && int64_t(p.y) < int64_t(y) + int64_t(height);
    }
    constexpr bool contains(const Rect& r) const {
        return int64_t(r.x) >= int64_t(x) &&
               int64_t(r.x) + int64_t(r.width) <= int64_t(x) + int64_t(width) &&
               int64_t(r.y) >= int64_t(y) &&
               int64_t(r.y) + int64_t(r.height) <= int64_t(y) + int64_t(height);
    }
    constexpr bool intersects(const Rect& r) const {
        return !empty() && !r.empty() &&
               int64_t(x) < int64_t(r.x) + int64_t(r.width) &&
               int64_t(x) + int64_t(width) > int64_t(r.x) &&
               int64_t(y) < int64_t(r.y) + int64_t(r.height) &&
               int64_t(y) + int64_t(height) > int64_t(r.y);
    }
    constexpr Rect intersected(const Rect& r) const {
        if (empty() || r.empty()) return Rect{0, 0, 0, 0};
        const int64_t l = std::max(int64_t(x), int64_t(r.x));
        const int64_t t = std::max(int64_t(y), int64_t(r.y));
        const int64_t rr = std::min(int64_t(x) + int64_t(width), int64_t(r.x) + int64_t(r.width));
        const int64_t b = std::min(int64_t(y) + int64_t(height), int64_t(r.y) + int64_t(r.height));
        if (rr <= l || b <= t) return Rect{0, 0, 0, 0};
        return Rect{detail::sat_i32(l), detail::sat_i32(t), detail::sat_i32(rr - l), detail::sat_i32(b - t)};
    }
    constexpr Rect united(const Rect& r) const {
        if (empty()) return r;
        if (r.empty()) return *this;
        const int64_t l = std::min(int64_t(x), int64_t(r.x));
        const int64_t t = std::min(int64_t(y), int64_t(r.y));
        const int64_t rr = std::max(int64_t(x) + int64_t(width), int64_t(r.x) + int64_t(r.width));
        const int64_t b = std::max(int64_t(y) + int64_t(height), int64_t(r.y) + int64_t(r.height));
        return Rect{detail::sat_i32(l), detail::sat_i32(t), detail::sat_i32(rr - l), detail::sat_i32(b - t)};
    }
    constexpr Rect inset(const Margins& m) const {
        const int64_t h = int64_t(m.left) + int64_t(m.right);
        const int64_t v = int64_t(m.top) + int64_t(m.bottom);
        return Rect{detail::sat_i32(int64_t(x) + int64_t(m.left)),
                    detail::sat_i32(int64_t(y) + int64_t(m.top)),
                    detail::sat_i32(std::max<int64_t>(0, int64_t(width) - h)),
                    detail::sat_i32(std::max<int64_t>(0, int64_t(height) - v))};
    }
    constexpr Rect outset(const Margins& m) const {
        const int64_t h = int64_t(m.left) + int64_t(m.right);
        const int64_t v = int64_t(m.top) + int64_t(m.bottom);
        return Rect{detail::sat_i32(int64_t(x) - int64_t(m.left)),
                    detail::sat_i32(int64_t(y) - int64_t(m.top)),
                    detail::sat_i32(int64_t(width) + h),
                    detail::sat_i32(int64_t(height) + v)};
    }
};

}  // namespace brocompositor
