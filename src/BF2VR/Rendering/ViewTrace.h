#pragma once
#include <Windows.h>
#include <array>
#include <atomic>
#include <mutex>
#include <format>
#include <Logging.h>

namespace BF2VR::ViewTrace {
inline std::atomic_bool enabled=false, pairTrial=false;
inline std::mutex gate;
inline unsigned presents=0,used=0,dropped=0;
inline const void* mainCamera=nullptr;
struct Entry {
    const void* view{};
    bool primary{};
    DWORD thread{};
    uintptr_t caller{};
    std::array<uintptr_t,12> stack{};
};
inline std::array<Entry,64> entries{};

inline void Observe(const void* view,const void* camera,bool primary,void* caller) {
    if(!enabled.load(std::memory_order_relaxed))return;
    std::lock_guard lock(gate);
    if(primary)mainCamera=camera;
    if(presents<120 || presents>=124 || (!primary && (!camera || camera!=mainCamera)))return;
    if(used==entries.size()){++dropped;return;}
    auto base=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto rva=[base](void* p) -> uintptr_t {
        auto address=reinterpret_cast<uintptr_t>(p);
        return address>=base && address-base<0x80000000ull?address-base:0;
    };
    auto& entry=entries[used++];
    entry={view,primary,GetCurrentThreadId(),rva(caller)};
    void* frames[16]{};
    const auto count=CaptureStackBackTrace(0,16,frames,nullptr);
    unsigned n=0;
    for(unsigned i=0;i<count && n<entry.stack.size();++i)
        if(auto relative=rva(frames[i]))entry.stack[n++]=relative;
}
inline void Present(int eye,uint64_t revision) {
    if(!enabled.load(std::memory_order_relaxed))return;
    std::lock_guard lock(gate);
    if(++presents<=120)return;
    Logging::Log(std::format("[ViewPath] present={} eye={} pose={} count={} dropped={}",presents,eye,revision,used,dropped));
    for(unsigned i=0;i<used;++i) {
        auto& e=entries[i];
        unsigned v=0,t=0;
        while(entries[v].view!=e.view)++v;
        while(entries[t].thread!=e.thread)++t;
        auto line=std::format("[ViewPath] {} {} view={} thread={} caller={:x} path",i,e.primary?"main":"shared",v,t,e.caller);
        for(auto relative:e.stack)if(relative)line+=std::format(" {:x}",relative);
        Logging::Log(line);
    }
    used=dropped=0;
    entries={};
    if(presents==124){enabled=false;mainCamera=nullptr;}
}
}
