#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <fstream>
#include <filesystem>
#include <cstdint>
#include <vector>

namespace BF2VR {
// Sample the background and foreground after the eye copy. Only poll older
// staging textures. Missing sequence numbers indicate skipped GPU readbacks.
class EyeStripTrace {
    struct Slot {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        std::array<uint64_t,6> meta{};
        bool pending=false;
    };
    std::array<Slot,6> ring{};
    unsigned seq=0,width=0,height=0;
    DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
    std::ofstream file;
    std::vector<char> row;
public:
    bool Active() const {return file.is_open();}
    void Stop() {
        file.close(); ring={}; seq=width=height=0;
    }
    bool Start(const std::filesystem::path& path) {
        if(Active())return false;
        file.open(path,std::ios::binary);
        return Active();
    }
    HRESULT Sample(ID3D11Device* device,ID3D11DeviceContext* ctx,ID3D11RenderTargetView* target,
                   unsigned eye,uint64_t revision,unsigned projectionEye,uint64_t projectionRevision,bool swapped) {
        if(!Active())return S_FALSE;
        Microsoft::WRL::ComPtr<ID3D11Resource> src;
        target->GetResource(&src);
        Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
        if(FAILED(src.As(&tex)))return E_INVALIDARG;
        D3D11_RENDER_TARGET_VIEW_DESC view{}; target->GetDesc(&view);
        if(view.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D)return E_NOTIMPL;
        return SampleTexture(device,ctx,tex.Get(),view.Format,eye,revision,projectionEye,projectionRevision,swapped);
    }
    HRESULT SampleTexture(ID3D11Device* device,ID3D11DeviceContext* ctx,ID3D11Texture2D* tex,DXGI_FORMAT typed,
                          unsigned eye,uint64_t revision,unsigned projectionEye,uint64_t projectionRevision,bool swapped) {
        if(!Active())return S_FALSE;
        const bool wide=typed==DXGI_FORMAT_R16G16B16A16_FLOAT;
        const unsigned stride=wide?8:4;
        D3D11_TEXTURE2D_DESC d{}; tex->GetDesc(&d);
        if(!width) {
            if(d.SampleDesc.Count!=1 || d.ArraySize!=1 || d.MipLevels!=1 || d.Height<16 ||
               (!wide && typed!=DXGI_FORMAT_R10G10B10A2_UNORM && typed!=DXGI_FORMAT_R8G8B8A8_UNORM && typed!=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB &&
                typed!=DXGI_FORMAT_B8G8R8A8_UNORM && typed!=DXGI_FORMAT_B8G8R8A8_UNORM_SRGB))return E_NOTIMPL;
            width=d.Width;height=d.Height;format=d.Format;
            row.resize(width*2);
            const uint32_t header[]={width,height};
            file.write(reinterpret_cast<const char*>(header),sizeof(header));
            auto staging=d; staging.Height=8; staging.Usage=D3D11_USAGE_STAGING; staging.BindFlags=staging.MiscFlags=0; staging.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            for(auto& slot:ring) {
                auto hr=device->CreateTexture2D(&staging,nullptr,&slot.texture);
                if(FAILED(hr))return hr;
            }
        }
        if(width!=d.Width || height!=d.Height || format!=d.Format)return E_FAIL;
        auto& s=ring[seq%ring.size()];
        if(s.pending) {
            D3D11_MAPPED_SUBRESOURCE m{};
            auto hr=ctx->Map(s.texture.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&m);
            if(SUCCEEDED(hr)) {
                for(unsigned band=0;band<2;++band)for(unsigned x=0;x<width;++x) {
                    unsigned sum=0;
                    for(unsigned y=0;y<4;++y)
                        sum+=static_cast<const uint8_t*>(m.pData)[(band*4+y)*m.RowPitch+x*stride+(wide?3:1)];
                    row[band*width+x]=static_cast<char>(sum/4);
                }
                ctx->Unmap(s.texture.Get(),0);
                file.write(reinterpret_cast<const char*>(s.meta.data()),sizeof(s.meta));
                file.write(row.data(),row.size());
                if(!file)return E_FAIL;
            } else if(hr!=DXGI_ERROR_WAS_STILL_DRAWING)return hr;
            s.pending=false;
        }
        if(seq<600) {
            s.meta={seq,GetTickCount64(),eye^(swapped?1u:0u),revision,projectionEye,projectionRevision};
            for(unsigned band=0;band<2;++band) {
                UINT y=height*(band?56:30)/100;
                D3D11_BOX box{0,y,0,width,y+4,1};
                ctx->CopySubresourceRegion(s.texture.Get(),0,0,band*4,0,tex,0,&box);
            }
            s.pending=true;
        }
        if(++seq==600+ring.size())Stop();
        return S_OK;
    }
};
}
