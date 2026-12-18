// Fault injection at the OS call boundary: no real mapping, file or handle.
#include "../tests/test_framework.h"
#include "../src/MemoryManagement/SharedMemoryCleanup.h"

using namespace LSX_LIB::Memory::detail;

LSX_TEST(MemoryCleanup, WindowsRetriesOnlyFailedOperations) {
    for (unsigned failures : {1u, 2u, 3u}) {
        int unmaps = 0, closes = 0;
        void* view = &unmaps;
        void* handle = &closes;
        auto detach = [&] {
            return detachWindows(view, handle, [&](void* p) {
                LSX_EXPECT_EQ(p, &unmaps);
                return ++unmaps > 1 || !(failures & 1);
            }, [&](void* p) {
                LSX_EXPECT_EQ(p, &closes);
                return ++closes > 1 || !(failures & 2);
            });
        };
        LSX_EXPECT_TRUE(!detach());
        LSX_EXPECT_EQ(view != nullptr, bool(failures & 1));
        LSX_EXPECT_EQ(handle != nullptr, bool(failures & 2));
        LSX_EXPECT_TRUE(detach() && detach());
        LSX_EXPECT_TRUE(!view && !handle);
        LSX_EXPECT_EQ(unmaps, 1 + int(bool(failures & 1)));
        LSX_EXPECT_EQ(closes, 1 + int(bool(failures & 2)));
    }
}

LSX_TEST(MemoryCleanup, SysVDetachAndRemovalHaveSeparateState) {
    for (unsigned failures : {1u, 2u, 3u}) {
        int detaches = 0, removals = 0, id = 42;
        void* view = &detaches;
        auto destroy = [&] {
            const bool detached = releaseMapping(view, [&](void* p) {
                LSX_EXPECT_EQ(p, &detaches);
                return ++detaches > 1 || !(failures & 1);
            });
            return removeSysVSegment(id, detached, [&](int segment) {
                LSX_EXPECT_EQ(segment, 42);
                return ++removals > 1 || !(failures & 2);
            });
        };
        LSX_EXPECT_TRUE(!destroy());
        LSX_EXPECT_EQ(view != nullptr, bool(failures & 1));
        LSX_EXPECT_EQ(id != -1, bool(failures & 2));
        LSX_EXPECT_TRUE(destroy() && destroy());
        LSX_EXPECT_TRUE(!view && id == -1);
        LSX_EXPECT_EQ(detaches, 1 + int(bool(failures & 1)));
        LSX_EXPECT_EQ(removals, 1 + int(bool(failures & 2)));
    }
}
