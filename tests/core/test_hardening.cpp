#include "brocompositor/event_queue.h"
#include "brocompositor/geometry.h"
#include "brocompositor/layout.h"
#include "brocompositor/window_manager.h"

#include "check.h"

#include <atomic>
#include <cstdint>
#include <limits>
#include <thread>
#include <vector>

using namespace brocompositor;

int main() {
    // 1. Extreme Rect & Margins overflow safety (must not trigger UBSan)
    {
        constexpr int32_t kMax = std::numeric_limits<int32_t>::max();
        constexpr int32_t kMin = std::numeric_limits<int32_t>::min();

        Rect huge{kMax - 10, kMax - 10, kMax, kMax};
        CHECK(huge.right() == kMax);
        CHECK(huge.bottom() == kMax);
        CHECK(huge.contains(Point{kMax - 5, kMax - 5}));
        CHECK(!huge.contains(Point{kMin, kMin}));

        Rect neg{kMin, kMin, kMax, kMax};
        CHECK(neg.right() == -1);
        CHECK(neg.intersects(Rect{-100, -100, 200, 200}));
        Rect inter = huge.intersected(Rect{kMax - 5, kMax - 5, 100, 100});
        CHECK(!inter.empty());
        Rect uni = neg.united(huge);
        CHECK(!uni.empty());

        Margins m{kMax, kMax, kMax, kMax};
        CHECK(m.horizontal() == kMax);
        CHECK(m.vertical() == kMax);
        Rect in = Rect{10, 10, 100, 100}.inset(m);
        CHECK(in.empty());
        Rect out = Rect{kMin, kMin, kMax, kMax}.outset(m);
        CHECK(out.x == kMin);

        Rect empty{10, 10, -50, 0};
        CHECK(empty.empty());
        CHECK(!empty.contains(Point{10, 10}));
        CHECK(empty.area() == 0);
    }

    // 2. Layout engine extreme gaps, NaN master_ratio, and snap_rect extremes
    {
        LayoutConfig cfg;
        cfg.gap_inner = std::numeric_limits<int32_t>::max();
        cfg.gap_outer = std::numeric_limits<int32_t>::max();
        cfg.master_ratio = std::numeric_limits<float>::quiet_NaN();
        cfg.master_count = 100000;

        std::vector<WindowId> wins = {1, 2, 3, 4, 5};
        for (LayoutMode mode : {LayoutMode::BSP, LayoutMode::MasterStack, LayoutMode::Columns, LayoutMode::Grid}) {
            auto res = compute_layout(mode, Rect{0, 0, 1920, 1080}, wins, cfg);
            CHECK_EQ(res.placements.size(), wins.size());
        }

        cfg.master_ratio = std::numeric_limits<float>::infinity();
        auto r2 = compute_layout(LayoutMode::MasterStack, Rect{0, 0, 1920, 1080}, wins, cfg);
        CHECK_EQ(r2.placements.size(), wins.size());

        // snap_rect with INT32_MIN / INT32_MAX coordinates
        Rect extreme{std::numeric_limits<int32_t>::min(), std::numeric_limits<int32_t>::min(), 100, 100};
        Rect area{std::numeric_limits<int32_t>::max() - 100, 0, 100, 100};
        Rect snapped = snap_rect(extreme, area, {area}, 16);
        (void)snapped;
        CHECK(true);
    }

    // 3. WindowManager hotplug & rapid add/change/remove churn
    {
        WindowManager wm;
        MonitorSnapshot m1;
        m1.id = 1;
        m1.primary = true;
        m1.bounds = Rect{0, 0, 1920, 1080};
        m1.work_area = Rect{0, 0, 1920, 1040};
        wm.handle(MonitorsChanged{{m1}});

        for (WindowId id = 1; id <= 30; ++id) {
            WindowSnapshot w;
            w.id = id;
            w.monitor = 1;
            w.frame = Rect{int32_t(id) * 10, int32_t(id) * 10, 400, 300};
            wm.handle(WindowAdded{w});
            wm.handle(FocusChanged{id});
        }
        // Hotplug remove all monitors while windows exist
        wm.handle(MonitorsChanged{{}});
        // Remove non-existent & duplicate windows
        wm.handle(WindowRemoved{9999});
        for (WindowId id = 1; id <= 30; ++id) {
            wm.handle(WindowRemoved{id});
            wm.handle(WindowRemoved{id});
        }
        // Re-add monitor
        wm.handle(MonitorsChanged{{m1}});
        CHECK(true);
    }

    // 4. Concurrent MessageQueue push/drain under TSan
    {
        MessageQueue<Event> q;
        std::atomic<bool> done{false};
        std::thread producer([&] {
            for (WindowId i = 1; i <= 500; ++i) {
                q.push(WindowRemoved{i});
            }
            done.store(true, std::memory_order_release);
        });
        size_t seen = 0;
        while (!done.load(std::memory_order_acquire) || q.size() > 0) {
            seen += q.drain().size();
        }
        producer.join();
        seen += q.drain().size();
        CHECK_EQ(seen, size_t(500));
    }

    return bctest::finish("test_hardening");
}
