#pragma once
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

namespace BF2VR {
// Track raw inputs independently of the two corrected eye images. One thread
// group owns the entire sample grid, so the verdict needs no CPU readback.
class StaleFrameGuard {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D11ComputeShader> compare;
    Ptr<ID3D11PixelShader> select;
    Ptr<ID3D11UnorderedAccessView> samples;
    Ptr<ID3D11ShaderResourceView> verdict;
    Ptr<ID3D11Texture2D> history[2];
    Ptr<ID3D11ShaderResourceView> views[2];
    UINT width=0,height=0;
    DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
    int last=-1, warm=0;
    bool failed=false;

    HRESULT Create(ID3D11Device* d,UINT w,UINT h,DXGI_FORMAT fmt) {
        static constexpr char shader[]=R"(
Texture2D<float4> inputFrame : register(t0);
RWStructuredBuffer<uint> dataRing : register(u0);
groupshared uint differences;
[numthreads(256,1,1)]
void CS(uint id : SV_GroupIndex) {
    uint w,h; inputFrame.GetDimensions(w,h);
    if(id==0) differences=0;
    GroupMemoryBarrierWithGroupSync();
    uint flags=0;
    for(uint i=id;i<4096;i+=256) {
        uint2 xy=((uint2(i%64,i/64)*2+1)*uint2(w,h))/128;
        uint3 rgb=asuint(inputFrame.Load(int3(xy,0)).rgb);
        // Mix each channel separately so equal brightness does not hide colour changes.
        uint v=rgb.x*73856093u ^ rgb.y*19349663u ^ rgb.z*83492791u;
        if(v!=dataRing[i]) flags|=1;
        if(v!=dataRing[i+4096]) flags|=2;
        if(v!=dataRing[i+8192]) flags|=4;
        dataRing[i+8192]=dataRing[i+4096];
        dataRing[i+4096]=dataRing[i];
        dataRing[i]=v;
    }
    InterlockedOr(differences,flags);
    GroupMemoryBarrierWithGroupSync();
    if(id==0) dataRing[12288]=(differences==3)?1:0;
}
Texture2D<float4> priorEye : register(t1);
StructuredBuffer<uint> decision : register(t2);
SamplerState linearClamp : register(s0);
float4 PS(float4 pos:SV_Position,float2 uv:TEXCOORD0):SV_Target {
    [branch] if(decision[12288]!=0) return priorEye.Load(int3(pos.xy,0));
    return inputFrame.SampleLevel(linearClamp,uv,0);
}
)";
        Ptr<ID3DBlob> code;
        HRESULT hr=D3DCompile(shader,sizeof(shader)-1,nullptr,nullptr,nullptr,"CS","cs_5_0",0,0,&code,nullptr);
        if(FAILED(hr))return hr;
        hr=d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&compare);
        if(FAILED(hr))return hr;
        code.Reset();
        hr=D3DCompile(shader,sizeof(shader)-1,nullptr,nullptr,nullptr,"PS","ps_5_0",0,0,&code,nullptr);
        if(FAILED(hr))return hr;
        hr=d->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&select);
        if(FAILED(hr))return hr;
        D3D11_BUFFER_DESC b{};
        b.ByteWidth=12289*sizeof(UINT); b.StructureByteStride=sizeof(UINT);
        b.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        b.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        Ptr<ID3D11Buffer> buffer;
        hr=d->CreateBuffer(&b,nullptr,&buffer); if(FAILED(hr))return hr;
        hr=d->CreateUnorderedAccessView(buffer.Get(),nullptr,&samples); if(FAILED(hr))return hr;
        hr=d->CreateShaderResourceView(buffer.Get(),nullptr,&verdict); if(FAILED(hr))return hr;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=w;desc.Height=h;desc.Format=fmt;
        desc.ArraySize=desc.MipLevels=desc.SampleDesc.Count=1;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        for(int i=0;i<2;++i) {
            hr=d->CreateTexture2D(&desc,nullptr,&history[i]); if(FAILED(hr))return hr;
            hr=d->CreateShaderResourceView(history[i].Get(),nullptr,&views[i]); if(FAILED(hr))return hr;
        }
        width=w;height=h;format=fmt;
        return S_OK;
    }
public:
    void Reset(){last=-1;warm=0;}
    bool Begin(ID3D11Device* d,ID3D11DeviceContext* c,ID3D11ShaderResourceView* input,
               ID3D11RenderTargetView* output,UINT w,UINT h,int eye) {
        if(eye<0 || eye>1 || failed){Reset();return false;}
        D3D11_RENDER_TARGET_VIEW_DESC desc{};output->GetDesc(&desc);
        if(width!=w || height!=h || format!=desc.Format) {
            *this=StaleFrameGuard{};
            if(FAILED(Create(d,w,h,desc.Format))) {failed=true;return false;}
        }
        if(last==eye)Reset();
        last=eye;
        ID3D11UnorderedAccessView* uav=samples.Get();
        c->CSSetShader(compare.Get(),nullptr,0);
        c->CSSetShaderResources(0,1,&input);
        c->CSSetUnorderedAccessViews(0,1,&uav,nullptr);
        c->Dispatch(1,1,1);
        uav=nullptr;input=nullptr;
        c->CSSetUnorderedAccessViews(0,1,&uav,nullptr);
        c->CSSetShaderResources(0,1,&input);
        c->CSSetShader(nullptr,nullptr,0);
        if(warm<3)++warm;
        else {
            ID3D11ShaderResourceView* srvs[]={views[eye].Get(),verdict.Get()};
            c->PSSetShaderResources(1,2,srvs);
            c->PSSetShader(select.Get(),nullptr,0);
        }
        return true;
    }
    void Finish(ID3D11DeviceContext* c,ID3D11RenderTargetView* output) {
        ID3D11ShaderResourceView* empty[2]={};
        c->PSSetShaderResources(1,2,empty);
        Ptr<ID3D11Resource> image;output->GetResource(&image);
        c->CopyResource(history[last].Get(),image.Get());
    }
};
}
