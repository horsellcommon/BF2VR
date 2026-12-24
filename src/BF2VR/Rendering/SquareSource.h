#pragma once
#include <Windows.h>
#include <dxgi.h>
#include <atomic>

namespace BF2VR {
// Frostbite reads the real client size. Resize only the game window and
// verify its backbuffer separately. Never change the monitor mode.
struct SquareSource {
    static constexpr unsigned side=2160;
    enum State { Idle, Waiting, Active, Restoring };
    State state=Idle;
    ULONGLONG deadline=0;
    unsigned width=0,height=0;
    RECT original{};
    HWND window=nullptr;
    static constexpr UINT flags=SWP_NOACTIVATE|SWP_NOZORDER|SWP_ASYNCWINDOWPOS;
    std::atomic_uint expected{0},matches{0};
    std::atomic_bool windowed{false};
    // After END the XR capture path no longer observes buffer sizes.
    // Only native successful Presents from the game may confirm restoration.
    std::atomic_uint exitSize{0},exitFrames{0};
    void WatchExit() {
        exitFrames=0;
        exitSize=Size(width,height);
    }
    void ObserveExit(UINT w,UINT h,HRESULT result,UINT presentFlags) {
        const auto target=exitSize.load();
        if(!target || (presentFlags&DXGI_PRESENT_TEST))return;
        if(result!=S_OK || Size(w,h)!=target)exitFrames=0;
        else if(exitFrames<4)++exitFrames;
    }
    static unsigned Size(unsigned w,unsigned h) { return MAKELONG(w,h); }
    bool Request(HWND h,ULONGLONG now) {
        RECT r{};DWORD owner=0;
        if(state!=Idle || !windowed || !h || !GetWindowThreadProcessId(h,&owner) ||
           owner!=GetCurrentProcessId() || IsIconic(h) || IsZoomed(h) || !GetWindowRect(h,&original) || !GetClientRect(h,&r) ||
           r.right<=0 || r.bottom<=0 || (r.right==side && r.bottom==side))return false;
        window=h;width=r.right;height=r.bottom;
        matches=0;expected=Size(side,side);
        const int dx=int(side)-r.right,dy=int(side)-r.bottom;
        if(!SetWindowPos(h,nullptr,original.left-dx/2,original.top-dy/2,
            original.right-original.left+dx,original.bottom-original.top+dy,flags)) {
            expected=0;return false;
        }
        state=Waiting;deadline=now+5000;return true;
    }
    void Observe(unsigned w,unsigned h,unsigned engineW,unsigned engineH) {
        const auto target=expected.load();
        if(!target)return;
        if(Size(w,h)!=target || engineW!=w || engineH!=h) matches=0;
        else if(matches<4) ++matches;
    }
    bool Restore(ULONGLONG now) {
        if(state==Idle)return true;
        DWORD owner=0;
        if(!GetWindowThreadProcessId(window,&owner) || owner!=GetCurrentProcessId())return false;
        expected=0;matches=0;expected=Size(width,height);
        state=Restoring;deadline=now+5000;
        return SetWindowPos(window,nullptr,original.left,original.top,
            original.right-original.left,original.bottom-original.top,flags)!=FALSE;
    }
    void Tick(bool running,ULONGLONG now) {
        if(state==Idle)return;
        if(state==Restoring) {
            if(matches>=4 || now>=deadline) { expected=0;state=Idle; }
            return;
        }
        if(!running || !windowed || IsIconic(window)) { Restore(now);return; }
        if(state==Waiting && matches>=4) state=Active;
        if((state==Waiting && now>=deadline) || (state==Active && matches==0))Restore(now);
    }
};
inline SquareSource squareSource;
}
