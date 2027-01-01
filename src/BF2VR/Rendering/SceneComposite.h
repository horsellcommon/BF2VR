#pragma once
#include "NativeEye.h"

namespace BF2VR::NativeEye {
// Reuse the game's final composition shader while the transformed HUD is bound.
// Store only our own output. The game owns the scene and HUD for this draw.
struct Composite {
    Target target;
    UINT side{};
    DXGI_FORMAT format{};
    uint64_t frame{};
    int eye=-1;
    bool failed=false;

    bool Prepare(ID3D11DeviceContext* ctx,UINT size,DXGI_FORMAT fmt) {
        if(failed) return false;
        if(side==size && format==fmt && target.output) return true;
        ComPtr<ID3D11Device> dev;
        ctx->GetDevice(&dev);
        D3D11_TEXTURE2D_DESC d{};
        d.Width=d.Height=size;
        d.ArraySize=d.MipLevels=d.SampleDesc.Count=1;
        d.Format=fmt;
        d.BindFlags=D3D11_BIND_RENDER_TARGET;
        Target next{};
        if(FAILED(dev->CreateTexture2D(&d,nullptr,&next.texture)) ||
           FAILED(dev->CreateRenderTargetView(next.texture.Get(),nullptr,&next.output))) {
            failed=true;
            return false;
        }
        target=std::move(next);
        side=size;
        format=fmt;
        return true;
    }

    template<class Draw>
    void Replay(ID3D11DeviceContext* ctx,uint64_t serial,int current,Draw&& draw) {
        ComPtr<ID3D11RenderTargetView> out;
        ComPtr<ID3D11DepthStencilView> depth;
        ctx->OMGetRenderTargets(1,&out,&depth);
        if(!out || depth) return;
        ComPtr<ID3D11ShaderResourceView> scene,hud;
        ctx->PSGetShaderResources(0,1,&scene);
        ctx->PSGetShaderResources(1,1,&hud);
        if(!scene || !hud) return;
        auto desc=[](ID3D11View* v) {
            ComPtr<ID3D11Resource> r;
            v->GetResource(&r);
            ComPtr<ID3D11Texture2D> t;
            D3D11_TEXTURE2D_DESC d{};
            if(SUCCEEDED(r.As(&t))) t->GetDesc(&d);
            return d;
        };
        auto s=desc(scene.Get()),h=desc(hud.Get()),b=desc(out.Get());
        if(b.Format!=DXGI_FORMAT_R8G8B8A8_UNORM || b.Width!=b.Height ||
           h.Width!=b.Width || h.Height!=b.Height || s.Width!=s.Height ||
           s.Format!=DXGI_FORMAT_R10G10B10A2_TYPELESS || s.Width<=b.Width ||
           s.Width>b.Width*1.51f || s.SampleDesc.Count!=1) return;
        D3D11_RENDER_TARGET_VIEW_DESC view{};
        out->GetDesc(&view);
        D3D11_VIEWPORT old{};
        D3D11_RECT rect{};
        UINT nv=1,nr=1;
        ctx->RSGetViewports(&nv,&old);
        ctx->RSGetScissorRects(&nr,&rect);
        if(nv!=1 || nr>1 || old.Width!=b.Width || old.Height!=b.Height ||
           old.TopLeftX || old.TopLeftY || !Prepare(ctx,s.Width,view.Format)) return;
        D3D11_VIEWPORT full{0,0,float(side),float(side),0,1};
        D3D11_RECT box{0,0,LONG(side),LONG(side)};
        ctx->OMSetRenderTargets(1,target.output.GetAddressOf(),nullptr);
        ctx->RSSetViewports(1,&full);
        ctx->RSSetScissorRects(1,&box);
        draw();
        ctx->RSSetScissorRects(nr,nr?&rect:nullptr);
        ctx->RSSetViewports(1,&old);
        ctx->OMSetRenderTargets(1,out.GetAddressOf(),nullptr);
        frame=serial;
        eye=current;
    }
    bool Matches(uint64_t serial,int current) const {
        return target.texture && frame==serial && eye==current;
    }
};
inline Composite composite{};
inline bool highRes=false;
}
