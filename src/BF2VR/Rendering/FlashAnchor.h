#pragma once
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
namespace BF2VR {
class FlashAnchor {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D11DeviceContext1> ctx;
    Ptr<ID3DDeviceContextState> state;
    Ptr<ID3D11ComputeShader> shader;
    Ptr<ID3D11Buffer> scratch,params;
    Ptr<ID3D11UnorderedAccessView> output;
public:
    struct Vent {float origin[4],x[4],y[4],z[4];};
    bool Initialize(ID3D11Device* device,ID3D11DeviceContext* immediate){
        Ptr<ID3D11Device1> dev;
        if(FAILED(device->QueryInterface(IID_PPV_ARGS(&dev)))||
           FAILED(immediate->QueryInterface(IID_PPV_ARGS(&ctx))))return false;
        auto level=device->GetFeatureLevel();
        D3D_FEATURE_LEVEL chosen{};
        if(FAILED(dev->CreateDeviceContextState(0,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device),&chosen,&state)))return false;
        // One group per draw. Validate the captured red flash material mix before moving any vertices.
        const char code[]=R"(
RWByteAddressBuffer vb:register(u0);
cbuffer Params:register(b0){float3 target;uint n;float4 origin,axisX,axisY,axisZ;};
groupshared float3 shift;
[numthreads(160,1,1)]
void main(uint i:SV_GroupIndex){
    if(i==0 && origin.w==0){
        shift=0;
        uint a=0,b=0,c=0,d=0,e=0;
        float3 center=0;
        for(uint k=0;k<n;k++){
            uint m=vb.Load(k*64+48);
            if(m==0x5d6469f8u)a++;
            if(m==0x65dc71eau)b++;
            if(m==0x622d6df8u)c++;
            if(m==0x71df7e21u)d++;
            if(m==0x51085c38u && vb.Load(k*64+60)==0x38003c00u){
                e++;center+=asfloat(vb.Load3(k*64));
            }
        }
        float3 delta=target-center*.25;
        if(a==80 && b==40 && c==12 && d==n-136 && e==4 && dot(delta,delta)<.36)shift=delta;
    }
    AllMemoryBarrierWithGroupSync();
    if(origin.w>0){
        // One thread owns a complete quad, including the distance gate.
        if(i>=n/4)return;
        uint addr=i*256;
        uint4 tail=vb.Load4(addr+48);
        uint color=tail.x&65535u;
        bool gray=(tail.x>>16)==color && (tail.y&65535u)==color;
        bool sparks=tail.x==0x593d5c00u && tail.y==0x38005577u && tail.w==0x38003c00u;
        bool smoke=gray && ((tail.y>>16)==0x34ccu && tail.w==0x39993c00u ||
                           (tail.y>>16)==0x3800u && tail.w==0x38003c00u);
        bool haze=gray && tail.y==color && color>=0x3c00u && color<0x4100u && tail.w==0x3c003c00u;
        if(tail.z!=0 || !(sparks||smoke||haze))return;
        float3 center=0;
        [unroll]for(uint j=0;j<4;j++)center+=asfloat(vb.Load3(addr+j*64))-origin.xyz;
        if(!(dot(center,center)<16*1.44))return;
        [unroll]for(uint k=0;k<4;k++){
            uint pos=addr+k*64;
            float3 d=asfloat(vb.Load3(pos))-origin.xyz;
            vb.Store3(pos,asuint(target+d.x*axisX.xyz+d.y*axisY.xyz+d.z*axisZ.xyz));
        }
        return;
    }
    if(i<n && any(shift!=0))vb.Store3(i*64,asuint(asfloat(vb.Load3(i*64))+shift));
})";
        Ptr<ID3DBlob> blob,errors;
        if(FAILED(D3DCompile(code,sizeof(code)-1,nullptr,nullptr,nullptr,"main","cs_5_0",0,0,&blob,&errors))){if(errors)fprintf(stderr,"%s",static_cast<const char*>(errors->GetBufferPointer()));return false;}
        D3D11_BUFFER_DESC b{};b.ByteWidth=16+sizeof(Vent);b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        if(FAILED(device->CreateBuffer(&b,nullptr,&params)))return false;
        b.ByteWidth=160*64;b.BindFlags=D3D11_BIND_VERTEX_BUFFER|D3D11_BIND_UNORDERED_ACCESS;
        b.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        if(FAILED(device->CreateBuffer(&b,nullptr,&scratch)))return false;
        D3D11_UNORDERED_ACCESS_VIEW_DESC v{};v.Format=DXGI_FORMAT_R32_TYPELESS;
        v.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;v.Buffer.NumElements=b.ByteWidth/4;v.Buffer.Flags=D3D11_BUFFER_UAV_FLAG_RAW;
        return SUCCEEDED(device->CreateUnorderedAccessView(scratch.Get(),&v,&output)) &&
            SUCCEEDED(device->CreateComputeShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&shader));
    }
    template<class Draw> bool Run(UINT count,UINT start,float x,float y,float z,Draw& draw,const Vent* vent=nullptr){
        if(!shader||(vent?(!count||count>240||count%6):(count!=204&&count!=240))||start%6)return false;
        Ptr<ID3D11Buffer> vb;UINT stride{},offset{};
        ctx->IAGetVertexBuffers(0,1,&vb,&stride,&offset);
        // The particle vertex ring can start on a different page from the
        // index ring. IA supplies the byte address of the first quad directly.
        if(!vb||stride!=64||offset%64)return false;
        D3D11_BUFFER_DESC b{};vb->GetDesc(&b);
        const UINT length=count/6*256;
        if(b.ByteWidth<length||offset>b.ByteWidth-length)return false;
        struct Params{float x,y,z;UINT n;Vent pose;} data{x,y,z,count/6*4,{}};
        if(vent)data.pose=*vent;
        Ptr<ID3DDeviceContextState> prev;
        ctx->SwapDeviceContextState(state.Get(),&prev);
        D3D11_BOX box{offset,0,0,offset+length,1,1};
        ctx->CopySubresourceRegion(scratch.Get(),0,0,0,0,vb.Get(),0,&box);
        ctx->UpdateSubresource(params.Get(),0,nullptr,&data,0,0);
        auto* cb=params.Get();auto* uav=output.Get();
        ctx->CSSetConstantBuffers(0,1,&cb);ctx->CSSetShader(shader.Get(),nullptr,0);
        ctx->CSSetUnorderedAccessViews(0,1,&uav,nullptr);ctx->Dispatch(1,1,1);
        uav=nullptr;ctx->CSSetUnorderedAccessViews(0,1,&uav,nullptr);
        ctx->SwapDeviceContextState(prev.Get(),nullptr);
        auto* temp=scratch.Get();UINT zero=0;
        ctx->IASetVertexBuffers(0,1,&temp,&stride,&zero);
        draw();
        auto* old=vb.Get();ctx->IASetVertexBuffers(0,1,&old,&stride,&offset);
        return true;
    }
};
}
