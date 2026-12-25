#pragma once
#include <dxgi1_4.h>
#include <d3d11.h>
#include <thread>
#include <wrl/client.h>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>

namespace BF2VR {
// Observe DXGI without changing the buffer selected by the D3D11 runtime.
// Present runs outside Runtime::mutex. Keep its pending row on the stack.
struct RotationTrace {
    struct State {
        int index=-1;
        long long count=-1;
    };
    static State Read(IDXGISwapChain* chain,DXGI_SWAP_EFFECT effect) {
        State state;
        UINT count=0;
        if(SUCCEEDED(chain->GetLastPresentCount(&count)))state.count=count;
        if(effect==DXGI_SWAP_EFFECT_FLIP_DISCARD || effect==DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL) {
            Microsoft::WRL::ComPtr<IDXGISwapChain3> flip;
            if(SUCCEEDED(chain->QueryInterface(IID_PPV_ARGS(&flip))))
                state.index=static_cast<int>(flip->GetCurrentBackBufferIndex());
        }
        return state;
    }
    using Clock=std::chrono::steady_clock;
    struct Sample {
        unsigned long long generation=0;
        unsigned seq=0,draws=0,deferred=0,interval=0,flags=0,buffers=0;
        bool produced=false,bound=false;
        DXGI_SWAP_EFFECT effect{};
        State before{};
        Clock::time_point entry{};
        int waitStatus=0; // 0 baseline, 1 completed, 2 timed out, -1 query failure
        long long waitUs=0;
    };
    std::atomic_bool active=false;
    std::atomic_uint draws=0,deferred=0;
    std::ofstream csv;
    unsigned long long generation=0;
    unsigned next=0;
    Microsoft::WRL::ComPtr<ID3D11Query> event;
    bool waitEnabled=false;
    void BeforeCopy(Sample& sample,ID3D11Device* device,ID3D11DeviceContext* ctx) {
        if(!active || !waitEnabled || sample.seq>=600 || sample.generation!=generation)return;
        if(!event) {
            D3D11_QUERY_DESC desc{D3D11_QUERY_EVENT,0};
            if(FAILED(device->CreateQuery(&desc,&event))) {
                sample.waitStatus=-1;waitEnabled=false;return;
            }
        }
        const auto start=Clock::now();
        ctx->End(event.Get());
        ctx->Flush();
        for(;;) {
            BOOL ready=FALSE;
            const auto hr=ctx->GetData(event.Get(),&ready,sizeof(ready),D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if(hr==S_OK && ready) {sample.waitStatus=1;break;}
            if(FAILED(hr)) {sample.waitStatus=-1;waitEnabled=false;break;}
            if(Clock::now()-start>=std::chrono::milliseconds(4)) {
                sample.waitStatus=2;
                event.Reset(); // don't reuse an outstanding query
                break;
            }
            std::this_thread::yield();
        }
        sample.waitUs=std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start).count();
    }
    void Stop() {
        active=false;waitEnabled=false;event.Reset();
        if(csv.is_open())csv.close();
    }
    bool Start(const std::filesystem::path& path,bool wait=false) {
        Stop();
        csv.open(path);
        if(!csv)return false;
        csv<<"seq,entry_us,buffers,effect,index_before,index_after,count_before,count_after,interval,flags,result,present_us,draws,deferred,hud_produced,hud_bound,gpu_wait_status,gpu_wait_us\n";
        ++generation;waitEnabled=wait;next=0;draws=0;deferred=0;active=true;
        return true;
    }
    Sample Begin(IDXGISwapChain* chain,const DXGI_SWAP_CHAIN_DESC& desc,UINT interval,UINT flags,
                 Clock::time_point entry,bool produced,bool bound) {
        return {generation,next++,draws.exchange(0),deferred.exchange(0),interval,flags,desc.BufferCount,
                produced,bound,desc.SwapEffect,Read(chain,desc.SwapEffect),entry};
    }
    void Finish(const Sample& s,State after,HRESULT result,long long duration,bool done) {
        if(!active || s.generation!=generation)return;
        csv<<s.seq<<','<<std::chrono::duration_cast<std::chrono::microseconds>(s.entry.time_since_epoch()).count()
           <<','<<s.buffers<<','<<s.effect<<','<<s.before.index<<','<<after.index<<','<<s.before.count
           <<','<<after.count<<','<<s.interval<<','<<s.flags<<','<<result<<','<<duration<<','<<s.draws
           <<','<<s.deferred<<','<<s.produced<<','<<s.bound<<','<<s.waitStatus<<','<<s.waitUs<<'\n';
        if(done || !csv)Stop();
    }
};
}
