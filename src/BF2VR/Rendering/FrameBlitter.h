#pragma once
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#ifdef BF2VR_DIAGNOSTICS
#include <GpuCopyTimer.h>
#endif
#include <string>
#include <cmath>
#include "StaleFrameGuard.h"

namespace BF2VR {
// Copy the finished per-eye game frame, rather than replaying intermediate
// engine draws. SwapDeviceContextState isolates every graphics-pipeline change.
class FrameBlitter {
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D11Device> device;
    Ptr<ID3D11DeviceContext1> context;
    Ptr<ID3DDeviceContextState> state;
    Ptr<ID3D11VertexShader> vertex;
    Ptr<ID3D11PixelShader> pixel,identityPixel;
    Ptr<ID3D11BlendState> overlayBlend;
    Ptr<ID3D11SamplerState> sampler;
    Ptr<ID3D11Texture2D> copy;
    Ptr<ID3D11ShaderResourceView> source;
    Ptr<ID3D11Buffer> pixelConstants;
    Ptr<ID3D11Buffer> shotData;
    Ptr<ID3D11PixelShader> shotPixel;
    Ptr<ID3D11BlendState> shotBlend;
    StaleFrameGuard guard;
    UINT constantBytes=0;
#ifdef BF2VR_DIAGNOSTICS
    GpuCopyTimer gpuTimer;
#endif
    UINT width = 0, height = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
public:
    HRESULT Initialize(ID3D11Device* input, ID3D11DeviceContext* immediate) {
        device = input;
#ifdef BF2VR_DIAGNOSTICS
        gpuTimer.Initialize(input);
#endif
        HRESULT hr = immediate->QueryInterface(IID_PPV_ARGS(&context)); if (FAILED(hr)) return hr;
        Ptr<ID3D11Device1> device1;
        hr = device.As(&device1); if (FAILED(hr)) return hr;
        D3D_FEATURE_LEVEL level = device->GetFeatureLevel(), chosen{};
        hr = device1->CreateDeviceContextState(0, &level, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), &chosen, &state);
        if (FAILED(hr)) return hr;
        const char* shader = R"(
struct Vertex { float4 position : SV_Position; float2 uv : TEXCOORD0; };
Vertex VS(uint id : SV_VertexID) {
    Vertex v; v.uv = float2((id << 1) & 2, id & 2);
    v.position = float4(v.uv * float2(2,-2) + float2(-1,1), 0, 1); return v;
}
Texture2D image : register(t0); SamplerState linearClamp : register(s0);
cbuffer Shot : register(b0) { float4 ends; float4 dims; };
float4 ShotPS(Vertex v) : SV_Target {
    float2 p=(v.uv*float2(2,-2)+float2(-1,1)-ends.xy)*dims.xy;
    float2 d=(ends.zw-ends.xy)*dims.xy;
    float dist=length(p-d*saturate(dot(p,d)/max(dot(d,d),.001)));
    float core=1-smoothstep(.65,1.65,dist);
    float halo=1-smoothstep(0,5,dist);
    float radius=length(p);
    // Compact white ignition, orange plume along the bore and diffuse spill.
    float2 axis=d*rsqrt(max(dot(d,d),.001));
    float along=clamp(dot(p,axis),0,min(29.0,length(d)));
    float plume=1-smoothstep(0,14-.32*along,length(p-axis*along));
    float hot=1-smoothstep(3,13,radius);
    float bloom=1-smoothstep(0,51,radius);
    float3 ignition=float3(1,.9,.72)*hot+float3(1,.43,.075)*plume+float3(.88,.205,.035)*bloom;
    float3 c=float3(1,.32,.18)*core+float3(.7,.02,0)*halo;
    if(dims.w==1)c=c.bgr;
    if(dims.w==2)c=c.grb;
    if(dims.w==3)c.g=c.r*.85;
    return float4(c+ignition*dims.z,0);
}
float4 PS(Vertex v) : SV_Target { return image.Sample(linearClamp, v.uv); }
)";
        Ptr<ID3DBlob> code, error;
        hr = D3DCompile(shader, strlen(shader), nullptr, nullptr, nullptr, "VS", "vs_5_0", 0, 0, &code, &error);
        if (FAILED(hr)) return hr;
        hr = device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &vertex); if (FAILED(hr)) return hr;
        code.Reset(); error.Reset();
        hr = D3DCompile(shader, strlen(shader), nullptr, nullptr, nullptr, "PS", "ps_5_0", 0, 0, &code, &error);
        if (FAILED(hr)) return hr;
        hr = device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &pixel); if (FAILED(hr)) return hr;
        identityPixel=pixel;
#ifdef BF2VR_DIAGNOSTICS
        code.Reset();error.Reset();
        hr=D3DCompile(shader,strlen(shader),nullptr,nullptr,nullptr,"ShotPS","ps_5_0",0,0,&code,&error);
        if(FAILED(hr))return hr;
        hr=device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shotPixel);
        if(FAILED(hr))return hr;
        D3D11_BUFFER_DESC cb{};cb.ByteWidth=32;cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        hr=device->CreateBuffer(&cb,nullptr,&shotData);if(FAILED(hr))return hr;
        D3D11_BLEND_DESC bd{};auto& rt=bd.RenderTarget[0];
        rt.BlendEnable=TRUE;rt.SrcBlend=rt.DestBlend=rt.DestBlendAlpha=D3D11_BLEND_ONE;
        rt.SrcBlendAlpha=D3D11_BLEND_ZERO;rt.BlendOp=rt.BlendOpAlpha=D3D11_BLEND_OP_ADD;
        rt.RenderTargetWriteMask=7;
        hr=device->CreateBlendState(&bd,&shotBlend);if(FAILED(hr))return hr;
#endif
        D3D11_SAMPLER_DESC desc{};
        desc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        desc.AddressU = desc.AddressV = desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        desc.MaxLOD = D3D11_FLOAT32_MAX;
        return device->CreateSamplerState(&desc, &sampler);
    }
    HRESULT SetPixelConstants(const void* data,UINT bytes) {
        if(!device || !context || !data || !bytes || bytes%16 || bytes>65536)return E_INVALIDARG;
        if(!pixelConstants || bytes!=constantBytes) {
            pixelConstants.Reset();D3D11_BUFFER_DESC desc{};desc.ByteWidth=bytes;
            desc.Usage=D3D11_USAGE_DYNAMIC;desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;desc.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
            HRESULT hr=device->CreateBuffer(&desc,nullptr,&pixelConstants);if(FAILED(hr))return hr;constantBytes=bytes;
        }
        D3D11_MAPPED_SUBRESOURCE mapped{};
        HRESULT hr=context->Map(pixelConstants.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped);if(FAILED(hr))return hr;
        memcpy(mapped.pData,data,bytes);context->Unmap(pixelConstants.Get(),0);return S_OK;
    }
    HRESULT SetPixelShaderSource(const std::string& text,std::string& errors) {
        if(!device)return E_UNEXPECTED;
        Ptr<ID3DBlob> code,error;
        HRESULT hr=D3DCompile(text.data(),text.size(),nullptr,nullptr,nullptr,"PS","ps_5_0",0,0,&code,&error);
        if(error)errors.assign(static_cast<const char*>(error->GetBufferPointer()),error->GetBufferSize());
        if(FAILED(hr))return hr;
        Ptr<ID3D11PixelShader> next;
        hr=device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&next);
        if(SUCCEEDED(hr))pixel=next;return hr;
    }
    HRESULT Copy(ID3D11Texture2D* backbuffer, DXGI_FORMAT typedFormat, ID3D11RenderTargetView* output, UINT outputWidth, UINT outputHeight,float clearAlpha=1.f,ID3D11ShaderResourceView* overlay=nullptr,[[maybe_unused]] bool centreHalf=false,int stereoEye=-1,float aimX=8.f,float aimY=8.f,const float* shot=nullptr,float flash=1.f,int color=0) {
        if (!context || !output) return E_INVALIDARG;
        if(overlay && !overlayBlend) {
            D3D11_BLEND_DESC blend{};
            auto& target=blend.RenderTarget[0];
            target.BlendEnable=TRUE;
            target.SrcBlend=target.SrcBlendAlpha=D3D11_BLEND_ONE;
            target.DestBlend=target.DestBlendAlpha=D3D11_BLEND_INV_SRC_ALPHA;
            target.BlendOp=target.BlendOpAlpha=D3D11_BLEND_OP_ADD;
            target.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
            const HRESULT hr=device->CreateBlendState(&blend,&overlayBlend);
            if(FAILED(hr))return hr;
        }
        D3D11_TEXTURE2D_DESC desc{}; backbuffer->GetDesc(&desc);
        if (!copy || width != desc.Width || height != desc.Height || format != typedFormat) {
            guard.Reset(); source.Reset(); copy.Reset();
            desc.Format = typedFormat; desc.SampleDesc = {1,0}; desc.MipLevels = desc.ArraySize = 1;
            desc.Usage = D3D11_USAGE_DEFAULT; desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            desc.CPUAccessFlags = desc.MiscFlags = 0;
            HRESULT hr = device->CreateTexture2D(&desc, nullptr, &copy); if (FAILED(hr)) return hr;
            hr = device->CreateShaderResourceView(copy.Get(), nullptr, &source); if (FAILED(hr)) return hr;
            width = desc.Width; height = desc.Height; format = typedFormat;
        }
#ifdef BF2VR_DIAGNOSTICS
        int gpuSlot = gpuTimer.Begin(context.Get());
#endif
        Ptr<ID3DDeviceContextState> previous;
        context->SwapDeviceContextState(state.Get(), &previous);
        D3D11_TEXTURE2D_DESC inputDesc{}; backbuffer->GetDesc(&inputDesc);
        if (inputDesc.SampleDesc.Count > 1) context->ResolveSubresource(copy.Get(), 0, backbuffer, 0, typedFormat);
        else context->CopyResource(copy.Get(), backbuffer);
        const float clear[4] = {0,0,0,clearAlpha}; context->ClearRenderTargetView(output, clear);
        context->OMSetRenderTargets(1, &output, nullptr);
        context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        context->OMSetDepthStencilState(nullptr, 0);
        context->RSSetState(nullptr);
        D3D11_VIEWPORT viewport{0,0,static_cast<float>(outputWidth),static_cast<float>(outputHeight),0,1};
#ifdef BF2VR_DIAGNOSTICS
        if(centreHalf) {
            viewport.TopLeftX=-.5f*viewport.Width;
            viewport.Width*=2.f;
        }
#endif
        context->RSSetViewports(1, &viewport);
        context->IASetInputLayout(nullptr); context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vertex.Get(), nullptr, 0); context->PSSetShader(pixel.Get(), nullptr, 0);
        context->GSSetShader(nullptr, nullptr, 0); context->HSSetShader(nullptr, nullptr, 0); context->DSSetShader(nullptr, nullptr, 0);
        ID3D11ShaderResourceView* srv = source.Get(); context->PSSetShaderResources(0, 1, &srv);
        ID3D11Buffer* constants=pixelConstants.Get();context->PSSetConstantBuffers(0,1,&constants);
        ID3D11SamplerState* sample = sampler.Get(); context->PSSetSamplers(0, 1, &sample);
        const bool guarded=guard.Begin(device.Get(),context.Get(),srv,output,outputWidth,outputHeight,
            !overlay && !centreHalf && pixel.Get()==identityPixel.Get() ? stereoEye : -1);
        context->Draw(3, 0);
        if(overlay) {
            context->PSSetShader(identityPixel.Get(),nullptr,0);
            context->PSSetShaderResources(0,1,&overlay);
            context->OMSetBlendState(overlayBlend.Get(),nullptr,0xffffffff);
            context->Draw(3,0);
        }
        srv = nullptr; context->PSSetShaderResources(0, 1, &srv);
        context->OMSetRenderTargets(0, nullptr, nullptr);
        if(guarded)guard.Finish(context.Get(),output);
        if(shot && shotPixel){
            const float data[]={shot[0],shot[1],shot[2],shot[3],540.f*viewport.Width/viewport.Height,540.f,flash,float(color)};
            context->UpdateSubresource(shotData.Get(),0,nullptr,data,0,0);
            context->OMSetRenderTargets(1,&output,nullptr);
            context->OMSetBlendState(shotBlend.Get(),nullptr,0xffffffff);
            context->PSSetShader(shotPixel.Get(),nullptr,0);
            ID3D11Buffer* cb=shotData.Get();context->PSSetConstantBuffers(0,1,&cb);
            context->Draw(3,0);
            context->OMSetRenderTargets(0,nullptr,nullptr);
        }
        // Draw after history capture so repeated frames never retain old aim marks.
        if(std::abs(aimX)<1.f && std::abs(aimY)<1.f) {
            const LONG x=LONG(viewport.TopLeftX+(.5f+.5f*aimX)*viewport.Width);
            const LONG y=LONG((.5f-.5f*aimY)*viewport.Height);
            const LONG r=LONG(outputHeight/220)+2;
            const LONG t=LONG(outputHeight/1500)+1;
            const float black[]={0,0,0,1},green[]={0,1,0,1};
            for(int border=1;border>=0;--border) {
                const LONG a=r+border,b=t+border;
                D3D11_RECT bars[]={{x-a,y-b,x+a,y+b},{x-b,y-a,x+b,y+a}};
                context->ClearView(output,border?black:green,bars,2);
            }
        }
        context->SwapDeviceContextState(previous.Get(), nullptr);
#ifdef BF2VR_DIAGNOSTICS
        gpuTimer.End(context.Get(), gpuSlot);
#endif
        return S_OK;
    }
};
}
