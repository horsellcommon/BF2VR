#pragma once
#include <PairCapture.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <algorithm>
#include <cmath>
#include <format>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <vector>
#include <Logging.h>

namespace BF2VR::LightingCapture {
using Microsoft::WRL::ComPtr;
inline constexpr unsigned side=2160;
inline std::atomic_bool enabled{},ready{};
inline std::vector<unsigned> pixels;
inline constexpr unsigned imagePixels=side*side;
inline bool lateSaved=false;
// Compare sparse green-channel HDR percentiles without blocking the render thread.
struct ExposureGate {
    ComPtr<ID3D11Texture2D> sample;
    bool pending=false,ready=false;
    float ratio=0;
    bool Check(ID3D11DeviceContext* ctx,ID3D11Texture2D* left,ID3D11Texture2D* right) {
        if(ready)return true;
        if(!sample) {
            ComPtr<ID3D11Device> dev;ctx->GetDevice(&dev);
            D3D11_TEXTURE2D_DESC d{};
            d.Width=32;d.Height=16;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
            d.Format=DXGI_FORMAT_R11G11B10_FLOAT;d.Usage=D3D11_USAGE_STAGING;
            d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            if(FAILED(dev->CreateTexture2D(&d,nullptr,&sample)))return false;
        }
        if(pending) {
            D3D11_MAPPED_SUBRESOURCE m{};
            if(FAILED(ctx->Map(sample.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&m)))return false;
            unsigned values[2][256]{};
            for(unsigned y=0;y<16;++y) {
                auto row=reinterpret_cast<const unsigned*>(static_cast<const char*>(m.pData)+y*m.RowPitch);
                for(unsigned x=0;x<32;++x)values[x/16][16*y+x%16]=(row[x]>>11)&2047;
            }
            ctx->Unmap(sample.Get(),0);
            pending=false;
            auto level=[](unsigned* v) {
                std::nth_element(v,v+204,v+256);
                unsigned g=v[204],e=g>>6;
                return e && e<31?std::ldexp(1.f+(g&63)/64.f,int(e)-15):0.f;
            };
            float a=level(values[0]),b=level(values[1]);
            ratio=a>0?b/a:0;
            if(ratio>.90f && ratio<1.11f)return ready=true;
        }
        for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x) {
            unsigned u=268+x*540,v=268+y*540;
            D3D11_BOX box{u,v,0,u+4,v+4,1};
            for(unsigned eye=0;eye<2;++eye)
                ctx->CopySubresourceRegion(sample.Get(),0,eye*16+4*x,4*y,0,eye?right:left,0,&box);
        }
        pending=true;
        return false;
    }
};
inline ExposureGate exposure;
struct Pair {
    std::array<ComPtr<ID3D11Texture2D>,4> copies;
    unsigned count{},wait{},offset{},serial{};
    uintptr_t first{},resolved{};
    unsigned resolvedCopies=0;
    bool sealed=false, late=false;
    unsigned boundaries=0,switches=0;
    bool capped=false,sharedTone=false;
    // Keep the two early outputs as controls. Sample the shared HDR surface
    // again just before lighting overwrites it and before tone mapping reads it.
    void Boundary(ID3D11DeviceContext* ctx,bool tone,unsigned frame,unsigned age,ID3D11RenderTargetView* clearing=nullptr,bool switching=false) {
        const unsigned index=tone?3:2;
        if(!enabled || sealed || age!=offset || frame!=serial || count!=(tone?2u:1u) ||
            (!PairCapture::pairedRun && pixels.size()<4*imagePixels) || (!switching && (boundaries & (1u<<index))))return;
        ComPtr<ID3D11Resource> resource;
        if(tone) {
            ComPtr<ID3D11ShaderResourceView> input;
            ctx->PSGetShaderResources(0,1,&input);
            if(!input)return;
            D3D11_SHADER_RESOURCE_VIEW_DESC view{};
            input->GetDesc(&view);
            if(view.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D || view.Texture2D.MostDetailedMip)return;
            input->GetResource(&resource);
        } else {
            ComPtr<ID3D11RenderTargetView> output;
            if(clearing)output=clearing;
            else ctx->OMGetRenderTargets(1,&output,nullptr);
            if(!output)return;
            D3D11_RENDER_TARGET_VIEW_DESC view{};
            output->GetDesc(&view);
            if(view.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D || view.Texture2D.MipSlice)return;
            output->GetResource(&resource);
        }
        ComPtr<ID3D11Texture2D> texture;
        if(FAILED(resource.As(&texture)))return;
        D3D11_TEXTURE2D_DESC d{};
        texture->GetDesc(&d);
        if(d.Width!=side || d.Height!=side || d.Format!=DXGI_FORMAT_R11G11B10_FLOAT ||
            d.ArraySize!=1 || d.SampleDesc.Count!=1)return;
        if(clearing && reinterpret_cast<uintptr_t>(texture.Get())!=(resolved?resolved:first))return;
        // Allow late transparent draws, but bound the diagnostic copy cost.
        if(switching && switches>=24){capped=true;return;}
        if(tone)sharedTone=reinterpret_cast<uintptr_t>(texture.Get())==first;
        auto& dst=copies[index];
        if(!dst) {
            ComPtr<ID3D11Device> dev;
            ctx->GetDevice(&dev);
            d.MipLevels=1;
            d.Usage=PairCapture::pairedRun?D3D11_USAGE_DEFAULT:D3D11_USAGE_STAGING;
            d.BindFlags=PairCapture::pairedRun?D3D11_BIND_SHADER_RESOURCE:0;
            d.MiscFlags=0;
            d.CPUAccessFlags=PairCapture::pairedRun?0:D3D11_CPU_ACCESS_READ;
            if(FAILED(dev->CreateTexture2D(&d,nullptr,&dst)))return;
        }
        ctx->CopySubresourceRegion(dst.Get(),0,0,0,0,texture.Get(),0,nullptr);
        boundaries|=1u<<index;
        if(switching)++switches;
        if(!tone && resolved && clearing)++resolvedCopies;
        if(!PairCapture::preview)Logging::Log(std::format("[Lighting] before={} offset={} sameResource={}",
            tone?"tone":switching?"unbind":clearing?"clear":"second",age,reinterpret_cast<uintptr_t>(texture.Get())==first));
    }

    void AfterDraw(ID3D11DeviceContext* ctx,unsigned frame,unsigned age) {
        if(!enabled || sealed || age>=6)return;
        ComPtr<ID3D11RenderTargetView> out;
        ctx->OMGetRenderTargets(1,&out,nullptr);
        if(!out){Logging::Log("[Lighting] No bound output");return;}
        D3D11_RENDER_TARGET_VIEW_DESC view{};
        out->GetDesc(&view);
        ComPtr<ID3D11Resource> r;
        out->GetResource(&r);
        ComPtr<ID3D11Texture2D> src;
        if(FAILED(r.As(&src))){Logging::Log("[Lighting] Not a 2D target");return;}
        D3D11_TEXTURE2D_DESC d{};
        src->GetDesc(&d);
        const bool array=view.ViewDimension==D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
        UINT mip=array?view.Texture2DArray.MipSlice:view.Texture2D.MipSlice;
        UINT slice=array?view.Texture2DArray.FirstArraySlice:0;
        if(!PairCapture::preview)Logging::Log(std::format("[Lighting] target={}x{} format={} view={} mips={} mip={} slices={} slice={} samples={}",
            d.Width,d.Height,int(d.Format),int(view.ViewDimension),d.MipLevels,mip,d.ArraySize,slice,d.SampleDesc.Count));
        if((!array && view.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D) ||
           mip>=d.MipLevels || slice>=d.ArraySize || (array && view.Texture2DArray.ArraySize!=1) ||
           (d.Width>>mip)<side || (d.Height>>mip)<side || d.Format!=DXGI_FORMAT_R11G11B10_FLOAT ||
           d.SampleDesc.Count!=1)return;
        const UINT sub=D3D11CalcSubresource(mip,slice,d.MipLevels);
        d.Width=d.Height=side;
        d.MipLevels=d.ArraySize=1;
        if(count>=2){++count;return;}
        if(PairCapture::pairedRun) {
            if(!count){first=reinterpret_cast<uintptr_t>(src.Get());serial=frame;offset=age;}
            ++count;
            return;
        }
        auto& dst=copies[count];
        if(!dst) {
            ComPtr<ID3D11Device> dev;
            ctx->GetDevice(&dev);
            d.Usage=D3D11_USAGE_STAGING;
            d.BindFlags=d.MiscFlags=0;
            d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            if(FAILED(dev->CreateTexture2D(&d,nullptr,&dst))) {
                enabled=false;
                Logging::Log("[Lighting] Allocation failed");
                return;
            }
        }
        D3D11_VIEWPORT v{};
        UINT n=1;
        ctx->RSGetViewports(&n,&v);
        const auto key=reinterpret_cast<uintptr_t>(src.Get());
        if(!count){first=key;serial=frame;offset=age;}
        D3D11_BOX region{0,0,0,side,side,1};
        ctx->CopySubresourceRegion(dst.Get(),0,0,0,0,src.Get(),sub,&region);
        Logging::Log(std::format("[Lighting] draw={} offset={} viewport={},{},{}x{} sameTarget={}",
            count,age,v.TopLeftX,v.TopLeftY,v.Width,v.Height,key==first));
        ++count;
    }
    void Present(ID3D11DeviceContext* ctx,unsigned age) {
        if(!enabled)return;
        if(!sealed) {
            if(count==2 && offset==age){
                sealed=true;
                late=boundaries==12;
                Logging::Log(std::format("[Lighting] boundary mask={}",boundaries));
            }
            else {
                count=boundaries=switches=0;
                if(age>=5){enabled=false;copies={};Logging::Log("[Lighting] No unambiguous pair");}
            }
            return;
        }
        if(++wait<5)return;
        if(wait>45){enabled=false;copies={};Logging::Log("[Lighting] Readback timeout");return;}
        for(unsigned i=0;i<(late?4u:2u);++i) {
            if(!copies[i])continue;
            D3D11_MAPPED_SUBRESOURCE m{};
            auto hr=ctx->Map(copies[i].Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&m);
            if(hr==DXGI_ERROR_WAS_STILL_DRAWING)return;
            if(FAILED(hr)){enabled=false;copies={};Logging::Log("[Lighting] Map failed");return;}
            for(unsigned y=0;y<side;++y)
                memcpy(pixels.data()+(i*side+y)*side,static_cast<unsigned char*>(m.pData)+m.RowPitch*y,side*4);
            ctx->Unmap(copies[i].Get(),0);
            copies[i].Reset();
        }
        enabled=false;
        lateSaved=late;
        ready=true;
    }
};
inline Pair pair;
inline void Save(const std::filesystem::path& folder) {
    if(!ready.exchange(false))return;
    std::ofstream file(folder/L"LightingPair.r11",std::ios::binary);
    file.write(reinterpret_cast<const char*>(pixels.data()),2*imagePixels*4);
    file.close();
    Logging::Log(file?"[Lighting] Both outputs saved":"[Lighting] Save failed");
    if(lateSaved) {
        std::ofstream lateFile(folder/L"BoundaryPair.r11",std::ios::binary);
        lateFile.write(reinterpret_cast<const char*>(pixels.data()+2*imagePixels),2*imagePixels*4);
        lateFile.close();
        Logging::Log(lateFile?"[Lighting] Boundary pair saved":"[Lighting] Boundary save failed");
    }
    PairCapture::busy=false;
}
}
