#pragma once
#include <array>
#include <cstdint>
#include <cstring>

namespace BF2VR {
struct alignas(16) ViewRecord {
    unsigned char bytes[0x1050]{};
    template<class T> T read(size_t offset) const {
        T value{};
        std::memcpy(&value,bytes+offset,sizeof(value));
        return value;
    }
    bool eligible() const {
        return read<uintptr_t>(0x9e0)==read<uintptr_t>(0x9e8) &&
            !read<uintptr_t>(0xf00) && !read<uintptr_t>(0xf10) &&
            read<uint32_t>(0xf18)==0 && read<uint16_t>(0xf1c)==2160 &&
            read<uint16_t>(0xf1e)==2160 && read<int>(0xf20)==0;
    }
};
static_assert(sizeof(ViewRecord)==0x1050);
struct ViewPairTrial {
    std::array<ViewRecord,2> views{};
    bool prepare(const void* source) {
        if(!source || reinterpret_cast<uintptr_t>(source)%16)return false;
        std::memcpy(&views[0],source,sizeof(ViewRecord));
        if(!views[0].eligible())return false;
        // The screen index identifies the display. The builder assigns each
        // output by array position. Keep borrowed inputs valid only for this call.
        views[1]=views[0];
        return true;
    }
    static bool distinct(uintptr_t table,uintptr_t end,uintptr_t capacity,
                         uintptr_t first,uintptr_t second) {
        return table && end>table && end-table==2*0x228 && capacity>=end &&
            first==table && second==table+0x228;
    }
};
}
