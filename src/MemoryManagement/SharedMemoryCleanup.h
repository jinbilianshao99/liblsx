#pragma once

// Internal, platform-neutral state transitions. The OS call must report success
// before we forget a resource. Both Windows operations are independent; even
// a handle without a mapped view must be closed (e.g. after a failed MapView).
namespace LSX_LIB::Memory::detail {
    template<class Release>
    bool releaseMapping(void*& resource, Release release) {
        if (resource && !release(resource)) return false;
        resource = nullptr;
        return true;
    }

    template<class Unmap, class Close>
    bool detachWindows(void*& view, void*& handle, Unmap unmap, Close close) {
        const bool unmapped = releaseMapping(view, unmap);
        const bool closed = releaseMapping(handle, close);
        return unmapped && closed;
    }

    // A successful IPC_RMID does not imply a successful shmdt. The segment id
    // becomes invalid for removal, but a pending mapping still needs a retry.
    template<class Remove>
    bool removeSysVSegment(int& id, bool detached, Remove remove) {
        if (id != -1 && !remove(id)) return false;
        id = -1;
        return detached;
    }
}
