#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <atomic>
#include <format>
#include <Logging.h>

namespace BF2VR::PairCapture {
inline std::atomic<unsigned> trigger{};
// Skip the diagnostic present and two follow-up presents for queued rendering.
inline std::atomic_uint quarantine{};
inline bool SkipPresent() {
    unsigned remaining=quarantine.load();
    while(remaining && !quarantine.compare_exchange_weak(remaining,remaining-1)) {}
    return remaining!=0;
}
inline bool samePose=false;
inline std::atomic_bool pairedRun{};
inline constexpr unsigned warmup=96;
inline std::atomic_bool automatic{};
inline std::atomic_bool preview{};
inline std::array<std::array<float,4>,2> framing{};
inline std::atomic_uint verified{};
inline std::atomic_uint64_t activePose{}, verifiedPose{};
inline std::atomic<float> weaponTrim{};
inline unsigned weaponSlot{}, weaponCalls[2]{}, armCalls[2]{};
inline std::atomic_uint requestedArmPercent{80};
inline unsigned armPercent=80;
inline std::atomic_uint request{}, restart{};
inline std::atomic_bool busy{};
using Microsoft::WRL::ComPtr;
enum class Stage { Ignore, Lighting, ToneMap, Final };
inline Stage Classify(DXGI_FORMAT input,DXGI_FORMAT output,bool depth,UINT count) {
    const bool packed=input==DXGI_FORMAT_R10G10B10A2_TYPELESS || input==DXGI_FORMAT_R10G10B10A2_UNORM;
    if(packed && output==DXGI_FORMAT_R11G11B10_FLOAT && count==3)return Stage::Lighting;
    if(input==DXGI_FORMAT_R11G11B10_FLOAT && output==DXGI_FORMAT_R10G10B10A2_UNORM && count==6)return Stage::ToneMap;
    if(packed && !depth && count==3 && (output==DXGI_FORMAT_R8G8B8A8_UNORM ||
        output==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB))return Stage::Final;
    return Stage::Ignore;
}
struct Sample {
    Stage stage{};
    ComPtr<ID3D11Texture2D> staging;
    uintptr_t resource{};
    unsigned present{};
    std::array<unsigned,256> pixels{};
    bool valid{};
};
struct Trace {
    std::array<Sample,48> samples{};
    unsigned frame{},used{},age{},misses{};
    void Draw(ID3D11DeviceContext* ctx,UINT count=3) {
        if(!frame)frame=trigger.exchange(0);
        if(!frame || age>=6 || used>=samples.size())return;
        ComPtr<ID3D11RenderTargetView> color;
        ComPtr<ID3D11DepthStencilView> depth;
        ctx->OMGetRenderTargets(1,&color,&depth);
        if(!color)return;
        D3D11_RENDER_TARGET_VIEW_DESC out{};
        color->GetDesc(&out);
        if(count==6 && out.Format!=DXGI_FORMAT_R10G10B10A2_UNORM)return;
        ComPtr<ID3D11ShaderResourceView> input;
        ctx->PSGetShaderResources(0,1,&input);
        if(!input)return;
        ComPtr<ID3D11Resource> resource;
        input->GetResource(&resource);
        ComPtr<ID3D11Texture2D> tex;
        if(FAILED(resource.As(&tex)))return;
        D3D11_TEXTURE2D_DESC d{};
        tex->GetDesc(&d);
        auto stage=Classify(d.Format,out.Format,depth.Get()!=nullptr,count);
        if(d.Width!=2160 || d.Height!=2160 || stage==Stage::Ignore ||
            d.SampleDesc.Count!=1 || d.ArraySize!=1)return;
        if(pairedRun){samples[used++].stage=stage;return;}
        auto& s=samples[used];
        ComPtr<ID3D11Device> dev;
        ctx->GetDevice(&dev);
        d.Width=d.Height=16;d.MipLevels=1;d.BindFlags=d.MiscFlags=0;
        d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        if(FAILED(dev->CreateTexture2D(&d,nullptr,&s.staging))){++misses;return;}
        // Sixteen small patches, spanning all quadrants. No full-frame readback.
        for(UINT y=0;y<4;++y)for(UINT x=0;x<4;++x) {
            UINT u=268+x*540,v=268+y*540;
            D3D11_BOX box{u,v,0,u+4,v+4,1};
            ctx->CopySubresourceRegion(s.staging.Get(),0,x*4,y*4,0,tex.Get(),0,&box);
        }
        s.resource=reinterpret_cast<uintptr_t>(tex.Get());
        s.stage=stage;
        s.present=age;
        ++used;
    }
    void Present(ID3D11DeviceContext* ctx) {
        if(!frame || ++age<10)return;
        for(unsigned i=0;i<used;++i) {
            auto& s=samples[i];
            if(s.valid)continue;
            D3D11_MAPPED_SUBRESOURCE m{};
            auto hr=ctx->Map(s.staging.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&m);
            if(hr==DXGI_ERROR_WAS_STILL_DRAWING && age<30)return;
            if(FAILED(hr))continue;
            for(unsigned y=0;y<16;++y)
                memcpy(s.pixels.data()+16*y,static_cast<unsigned char*>(m.pData)+y*m.RowPitch,64);
            ctx->Unmap(s.staging.Get(),0);
            s.valid=true;
        }
        Logging::Log(std::format("[PairGPU] trigger={} draws={} allocationFailures={}",frame,used,misses));
        for(unsigned i=0;i<used;++i) {
            const auto& s=samples[i];
            unsigned id=0,changed=0,variation=0;
            while(samples[id].resource!=s.resource)++id;
            int previous=int(i)-1;
            while(previous>=0 && samples[previous].stage!=s.stage)--previous;
            const bool compare=previous>=0 && s.valid && samples[previous].valid && samples[previous].present==s.present;
            const unsigned mask=s.stage==Stage::ToneMap?0xffffffffu:0x3fffffffu;
            const char* pass=s.stage==Stage::ToneMap?"tone":s.stage==Stage::Lighting?"lighting":"final";
            for(unsigned j=0;j<256;++j){
                variation+=((s.pixels[j]^s.pixels[0])&mask)!=0;
                if(compare)changed+=((s.pixels[j]^samples[previous].pixels[j])&mask)!=0;
            }
            Logging::Log(std::format("[PairGPU] presentOffset={} pass={} texture={} valid={} variation={} samePresentDiff={}",
                s.present,pass,id,s.valid,variation,compare?int(changed):-1));
        }
        *this={};
    }
};
inline Trace trace;
}
