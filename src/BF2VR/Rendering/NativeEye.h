#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <atomic>
#include <format>
#include <utility>

namespace BF2VR::NativeEye {
using Microsoft::WRL::ComPtr;
struct Target {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11RenderTargetView> output;
    ComPtr<ID3D11ShaderResourceView> input;
};
using Pair = std::array<Target,2>;

inline HRESULT Allocate(ID3D11Device* device, UINT width, UINT height, Pair& targets) {
    if (!device || !width || !height || width>16384 || height>16384) return E_INVALIDARG;
    D3D11_TEXTURE2D_DESC d{};
    d.Width=width; d.Height=height; d.ArraySize=d.MipLevels=d.SampleDesc.Count=1;
    d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    d.BindFlags=D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    Pair next{};
    for(auto& t:next) {
        HRESULT hr=device->CreateTexture2D(&d,nullptr,&t.texture);
        if(FAILED(hr)) return hr;
        hr=device->CreateRenderTargetView(t.texture.Get(),nullptr,&t.output);
        if(FAILED(hr)) return hr;
        hr=device->CreateShaderResourceView(t.texture.Get(),nullptr,&t.input);
        if(FAILED(hr)) return hr;
    }
    targets=std::move(next);
    return S_OK;
}

// Sample only the immediate context. IDs correlate bindings within this frame.
struct Census {
    struct Image { UINT id{},w{},h{},format{}; };
    struct Pass {
        Image color,depth;
        Image inputs[4];
        D3D11_VIEWPORT viewport{};
        UINT count{};
    };
    std::array<Pass,128> passes{};
    std::array<uintptr_t,512> ids{};
    UINT used{}, resources{}, geometry{};
    Image Describe(ID3D11Resource* r) {
        if(!r) return {};
        D3D11_RESOURCE_DIMENSION type{};
        r->GetType(&type);
        if(type!=D3D11_RESOURCE_DIMENSION_TEXTURE2D) return {};
        D3D11_TEXTURE2D_DESC d{};
        static_cast<ID3D11Texture2D*>(r)->GetDesc(&d);
        auto key=reinterpret_cast<uintptr_t>(r);
        UINT i=0;
        while(i<resources && ids[i]!=key) ++i;
        if(i==resources && i<ids.size()) ids[resources++]=key;
        return {i<resources?i+1:0,d.Width,d.Height,static_cast<UINT>(d.Format)};
    }
    Image Binding(ID3D11View* view) {
        ComPtr<ID3D11Resource> resource;
        if(view) view->GetResource(&resource);
        return Describe(resource.Get());
    }
    void Draw(ID3D11DeviceContext* ctx, UINT count) {
        if(used>=passes.size()) return;
        if(count>6 && (++geometry%128)!=1) return;
        auto& p=passes[used++];
        p.count=count;
        UINT n=1;
        ctx->RSGetViewports(&n,&p.viewport);
        ComPtr<ID3D11RenderTargetView> color;
        ComPtr<ID3D11DepthStencilView> depth;
        ctx->OMGetRenderTargets(1,&color,&depth);
        p.color=Binding(color.Get());
        p.depth=Binding(depth.Get());
        ID3D11ShaderResourceView* inputs[4]{};
        ctx->PSGetShaderResources(0,4,inputs);
        for(UINT i=0;i<4;++i) {
            p.inputs[i]=Binding(inputs[i]);
            if(inputs[i]) inputs[i]->Release();
        }
    }
};
// A negative request ends the trial. Only the camera thread touches settings.
inline std::atomic<float> request{0};
inline float TrialScale(UINT w,UINT h,UINT xrW,UINT xrH) {
    if(!w || w!=h || !xrW || !xrH) return 0;
    float ratio=float(xrW>xrH?xrW:xrH)/float(w);
    return ratio>1.f && ratio<=1.5f ? ratio : 0.f;
}
struct Override {
    const void* owner{};
    float prior{}, applied{};
    bool Step(const void* key,float& value,float desired) {
        if(owner) {
            if(desired>0) return false;
            bool restore=key==owner && value==applied;
            if(restore) value=prior;
            owner=nullptr;
            return restore;
        }
        if(!(desired>1 && desired<=1.5f && value>=.25f && value<desired)) return false;
        owner=key; prior=value; applied=value=desired;
        return true;
    }
};
inline Override trial{};
inline bool enabled=false;
inline unsigned frames=0;
inline Census sample{};
template<class Log>
void Present(ID3D11Device* device, ID3D11Texture2D* source, UINT width, UINT height, int eye, Log log) {
    if(!enabled) return;
    ++frames;
    if(frames!=121 && frames!=181 && frames!=241) return;
    D3D11_TEXTURE2D_DESC d{};
    source->GetDesc(&d);
    const float desired=frames==121?TrialScale(d.Width,d.Height,width,height):-1.f;
    log(std::format("[NativeEye] frame={} activeRequest={} nextRequest={}",frames,request.load(),desired));
    auto label=[](Census::Image a) {
        return a.w?std::format("{}@{}x{}/{}",a.id,a.w,a.h,a.format):std::string("-");
    };
    log(std::format("[NativeEye] source={} eye={} target={}x{} samples={}",
        label(sample.Describe(source)),eye,width,height,sample.used));
    for(UINT i=0;i<sample.used;++i) {
        auto& p=sample.passes[i];
        log(std::format("[NativeEye] {} count={} viewport={}x{} color={} depth={} inputs={} {} {} {}",
            i,p.count,p.viewport.Width,p.viewport.Height,label(p.color),label(p.depth),
            label(p.inputs[0]),label(p.inputs[1]),label(p.inputs[2]),label(p.inputs[3])));
    }
    sample=Census{};
    request=desired;
    if(frames==241 || desired==0) enabled=false;
}
}
