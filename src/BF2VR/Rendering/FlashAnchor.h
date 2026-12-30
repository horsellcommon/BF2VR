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
    static bool Matches(UINT count,bool cluster=false){return ((count>=6 && count<=(cluster?90u:54u)) || (count>=96 && count<=12288)) && count%6==0;}
    struct Vent {float origin[4],x[4],y[4],z[4];};
    bool Initialize(ID3D11Device* device,ID3D11DeviceContext* immediate){
        Ptr<ID3D11Device1> dev;
        if(FAILED(device->QueryInterface(IID_PPV_ARGS(&dev)))||
           FAILED(immediate->QueryInterface(IID_PPV_ARGS(&ctx))))return false;
        auto level=device->GetFeatureLevel();
        D3D_FEATURE_LEVEL chosen{};
        if(FAILED(dev->CreateDeviceContextState(0,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device),&chosen,&state)))return false;
        // One group per draw. Identify a compact luminous cluster at the local emitter, independent of weapon and colour.
        const char code[]=R"(
RWByteAddressBuffer vb:register(u0);
cbuffer Params:register(b0){float3 target;uint n;float4 origin,axisX,axisY,axisZ;};
#define STRIDE ((uint)axisZ.w)
groupshared uint candidates[128];
groupshared uint found,probeLayer;
groupshared float3 shift;
groupshared float3 cluster;
float3 quadCenter(uint addr){
    float3 sum=0;
    [unroll]for(uint j=0;j<4;j++)sum+=asfloat(vb.Load3(addr+j*STRIDE));
    return sum*.25;
}
uint layer(uint addr){
    uint3 tail=vb.Load3(addr+52);
    if(tail.y!=0)return 0;
    uint alpha=tail.x>>16;
    if(alpha==0x3c00u && tail.z==0x3c00u)return 1;
    if(alpha==0x3800u && tail.z==0x38003c00u)return 2;
    if(tail.z==0x3a723c00u)return 3;
    return 0;
}
[numthreads(128,1,1)]
void main(uint i:SV_GroupIndex){
    // The distortion pass can pack multiple expanding sprites into a single draw.
    // Each thread owns one quad. Never move distant impacts sharing this buffer.
    if(origin.w==0 && axisX.w>0 && axisY.w>0){
        for(uint vertex=i*4;vertex<n;vertex+=512){
            uint addr=vertex*STRIDE;
            uint4 tail=vb.Load4(addr+48);
            bool distortion=STRIDE==64 && n<=60 && layer(addr)==1 && all(tail.xy==0x3c003c00u);
            // The four late companions survive after the core has expired.
            // Their own material signature is stable in both vertex layouts.
            bool residual=axisZ.y==3 && all(tail==uint4(0x3c003c00u,0x32353c00u,0,0x3a723c00u));
            // The orange centre survives in a small tail batch after the core
            // disappears. Identify it by material, independent of batch order.
            bool ember=axisZ.y==3 && n<=60 &&
                all(tail==uint4(0x5791609bu,0x38004d7bu,0,0x38003c00u));
            if(!distortion && !residual && !ember)continue;
            float3 c=quadCenter(addr);
            float3 d=c-origin.xyz;
            if(dot(d,d)<((distortion || ember)?.64:.16)){
                [unroll]for(uint j=0;j<4;j++)vb.Store3(addr+j*STRIDE,asuint(c));
            }
        }
    }
    AllMemoryBarrierWithGroupSync();
    // Compact only nearby flash particles before scanning a shared scene ring.
    if(i==0)found=0;
    GroupMemoryBarrierWithGroupSync();
    if(origin.w==0){
        for(uint v=i*4;v<n;v+=512){
            uint kind=layer(v*STRIDE);
            if(kind==0)continue;
            float3 d=quadCenter(v*STRIDE)-origin.xyz;
            if(dot(d,d)>.64)continue;
            uint slot;
            InterlockedAdd(found,1,slot);
            if(slot<128)candidates[slot]=v;
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if(i==0 && origin.w==0){
        probeLayer=0;
        uint nearby=min(found,128u);
        shift=0;
        float3 sum=0;
        uint cores=0;
        for(uint indexk=0;indexk<nearby;indexk++){
            uint k=candidates[indexk];
            if(layer(k*STRIDE)!=1)continue;
            float3 d=quadCenter(k*STRIDE)-origin.xyz;
            if(dot(d,d)<.16){sum+=d;cores++;}
        }
        cluster=origin.xyz+sum/max(1u,cores);
        // Some emitters have a single centre sprite, others a fan of sparks.
        // Use the centroid for a fan, never the average of multiple effects.
        float3 center=cluster;
        uint singles=0;
        for(uint indexj=0;indexj<nearby;indexj++){
            uint j=candidates[indexj];
            if(layer(j*STRIDE)!=2)continue;
            float3 p=quadCenter(j*STRIDE);
            if(dot(p-cluster,p-cluster)<.04){center=p;singles++;}
        }
        if(singles!=1)center=cluster;
        // A long jet has its bright sprite downstream. Locate its base
        // from the current particles even after they leave the spawn point.
        float3 axis=center-cluster;
        bool fan=axisZ.x>0 && singles>1 && cores>=16;
        if(fan)axis=axisY.xyz-target;
        if((fan || (singles==1 && cores>=16)) && dot(axis,axis)>.01){
            axis=normalize(axis);
            float rear=0;
            for(uint indexb=0;indexb<nearby;indexb++){
            uint b=candidates[indexb];
                if(layer(b*STRIDE)!=1)continue;
                float3 d=quadCenter(b*STRIDE)-cluster;
                if(dot(d,d)<.09)rear=min(rear,dot(d,axis));
            }
            float3 baseSum=0;
            uint baseCount=0;
            for(uint indexv=0;indexv<nearby;indexv++){
            uint v=candidates[indexv];
                if(layer(v*STRIDE)!=1)continue;
                float3 d=quadCenter(v*STRIDE)-cluster;
                if(dot(d,d)<.09 && dot(d,axis)<=rear+.035){baseSum+=d;baseCount++;}
            }
            if(baseCount>=2){
                float3 root=baseSum/max(baseCount,1u);
                center=cluster+(fan?axis*dot(root,axis):root);
            }
        }
        // Isolate companion layers only in a confirmed local plume.
        if(axisX.w>0 && cores>=16 && axisZ.y>0)
            probeLayer=axisZ.y==3?4:(axisZ.y==1?3:2);
        float3 delta=target-center;
        if(cores>=16 && dot(delta,delta)<.36)shift=delta;
        // ClusterShot draws an expanding white sprite 20 cm along the bore,
        // plus a small independent batch of sparks around the emitter.
        if(axisX.w>0 && n<=60){
            float3 sumGlow=0;
            uint glows=0;
            for(uint g=0;g<n;g+=4){
                uint addr=g*STRIDE;
                float3 d=quadCenter(addr)-origin.xyz;
                if(layer(addr)==2 && (vb.Load(addr+48)&0xffffu)==0x6495u && dot(d,d)<.09){
                    sumGlow+=d;glows++;
                }
            }
            if(glows>0 && axisZ.y==3)probeLayer=5;
            if(glows>0){
                cluster=origin.xyz+sumGlow/glows;
                shift=target-cluster;
            }
            if(n==4 && layer(0)==1 && all(vb.Load2(48)==0x3c003c00u)){
                cluster=quadCenter(0);
                float3 d=cluster-origin.xyz;
                // Expanding ring survives beyond the plume's 40 cm gate.
                // Keep the local, single-quad and colour checks above.
                if(dot(d,d)<.64 && dot(axisX.xyz-cluster,axisX.xyz-cluster)<.64)
                    shift=axisX.xyz-cluster;
            }
            if(glows>0 && dot(shift,shift)>.36)shift=0;
        }
        else
        // A separate small glow batch may share the emitter with a larger plume.
        if(n<=36){
            cluster=origin.xyz;
            float3 follow=target-cluster;
            if(dot(follow,follow)<.36)shift=follow;
        }
    }
    AllMemoryBarrierWithGroupSync();
    if(origin.w>0){
        // One thread owns a complete quad, including the distance gate.
        if(i>=n/4)return;
        uint addr=i*4*STRIDE;
        uint4 tail=vb.Load4(addr+48);
        uint color=tail.x&65535u;
        bool gray=(tail.x>>16)==color && (tail.y&65535u)==color;
        bool sparks=tail.x==0x593d5c00u && tail.y==0x38005577u && tail.w==0x38003c00u;
        bool smoke=gray && ((tail.y>>16)==0x34ccu && tail.w==0x39993c00u ||
                           (tail.y>>16)==0x3800u && tail.w==0x38003c00u);
        bool haze=gray && tail.y==color && color>=0x3c00u && color<0x4100u && tail.w==0x3c003c00u;
        if(tail.z!=0 || !(sparks||smoke||haze))return;
        float3 center=0;
        [unroll]for(uint j=0;j<4;j++)center+=asfloat(vb.Load3(addr+j*STRIDE))-origin.xyz;
        if(!(dot(center,center)<16*1.44))return;
        [unroll]for(uint k=0;k<4;k++){
            uint pos=addr+k*STRIDE;
            float3 d=asfloat(vb.Load3(pos))-origin.xyz;
            vb.Store3(pos,asuint(target+d.x*axisX.xyz+d.y*axisY.xyz+d.z*axisZ.xyz));
        }
        return;
    }
    if(i<found && found<=128 && (any(shift!=0) || probeLayer!=0)){
        i=candidates[i]/4;
        uint first=i*4*STRIDE;
        uint part=layer(first);
        float3 offset=quadCenter(first)-cluster;
        // Diagnostic: retain only the local luminous core. Do not collapse
        // other emitters sharing the scene buffer.
        bool companion=probeLayer==4 && (part==2 || part==3);
        bool spark=probeLayer==5 && part==2 && (vb.Load(first+48)&0xffffu)==0x6495u;
        if((companion || spark || (probeLayer!=0 && part==probeLayer)) && dot(offset,offset)<.16){
            [unroll]for(uint j=0;j<4;j++)vb.Store3(first+j*STRIDE,asuint(target));
            return;
        }
        if(axisX.w>0 && n==4 && part==1){
            // Reorient the expanding ring with the bore. Preserve its size and UV order.
            float3 edge=asfloat(vb.Load3(STRIDE))-asfloat(vb.Load3(0));
            float3 side=asfloat(vb.Load3(2*STRIDE))-asfloat(vb.Load3(0));
            float3 normal=cross(edge,side);
            float3 bore=axisX.xyz-target;
            if(dot(normal,normal)>1e-12 && dot(bore,bore)>1e-6){
                normal=normalize(normal);bore=normalize(bore);
                if(dot(normal,bore)<0)normal=-normal;
                float3 w=cross(normal,bore);
                [unroll]for(uint j=0;j<4;j++){
                    float3 d=asfloat(vb.Load3(j*STRIDE))-cluster;
                    float3 rotated=d+cross(w,d)+cross(w,cross(w,d))/(1+dot(normal,bore));
                    vb.Store3(j*STRIDE,asuint(axisX.xyz+rotated));
                }
                return;
            }
        }
        if(axisX.w>0 && n<=60){
            if(part==2 && (vb.Load(first+48)&0xffffu)!=0x6495u)return;
            if(part!=2 && !(n==4 && part==1))return;
        }
        else if(n<=36){
            uint intensity=vb.Load(first+52)&0xffffu;
            if(part!=2 || intensity<0x4800u || intensity>=0x4900u || dot(offset,offset)>.0064)return;
        }
        if(!part || dot(offset,offset)>(part==1?.16:.0625))return;
        [unroll]for(uint k=0;k<4;k++){uint pos=first+k*STRIDE;vb.Store3(pos,asuint(asfloat(vb.Load3(pos))+shift));}
    }
})";
        Ptr<ID3DBlob> blob,errors;
        if(FAILED(D3DCompile(code,sizeof(code)-1,nullptr,nullptr,nullptr,"main","cs_5_0",0,0,&blob,&errors))){if(errors)fprintf(stderr,"%s",static_cast<const char*>(errors->GetBufferPointer()));return false;}
        D3D11_BUFFER_DESC b{};b.ByteWidth=16+sizeof(Vent);b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        if(FAILED(device->CreateBuffer(&b,nullptr,&params)))return false;
        b.ByteWidth=8192*96;b.BindFlags=D3D11_BIND_VERTEX_BUFFER|D3D11_BIND_UNORDERED_ACCESS;
        b.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        if(FAILED(device->CreateBuffer(&b,nullptr,&scratch)))return false;
        D3D11_UNORDERED_ACCESS_VIEW_DESC v{};v.Format=DXGI_FORMAT_R32_TYPELESS;
        v.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;v.Buffer.NumElements=b.ByteWidth/4;v.Buffer.Flags=D3D11_BUFFER_UAV_FLAG_RAW;
        return SUCCEEDED(device->CreateUnorderedAccessView(scratch.Get(),&v,&output)) &&
            SUCCEEDED(device->CreateComputeShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&shader));
    }
    template<class Draw> bool Run(UINT count,UINT start,float x,float y,float z,Draw& draw,const Vent* vent=nullptr,const float* spawn=nullptr,const float* clusterTip=nullptr,bool hideRing=false,const float* forwardTip=nullptr,unsigned probe=0){
        if(!shader||(vent?(!count||count>240||count%6):!Matches(count,clusterTip!=nullptr))||start%6)return false;
        Ptr<ID3D11Buffer> vb;UINT stride{},offset{};
        ctx->IAGetVertexBuffers(0,1,&vb,&stride,&offset);
        // The particle vertex ring can start on a different page from the
        // index ring. IA supplies the byte address of the first quad directly.
        if(!vb || offset%4 || (stride!=64 && (vent || stride!=96)))return false;
        D3D11_BUFFER_DESC b{};vb->GetDesc(&b);
        const UINT length=count/6*4*stride;
        if(b.ByteWidth<length||offset>b.ByteWidth-length)return false;
        struct Params{float x,y,z;UINT n;Vent pose;} data{x,y,z,count/6*4,{}};
        if(vent)data.pose=*vent;
        else if(spawn)memcpy(data.pose.origin,spawn,3*sizeof(float));
        if(clusterTip && !vent){
            memcpy(data.pose.x,clusterTip,3*sizeof(float));
            data.pose.x[3]=1;data.pose.y[3]=hideRing?1.f:0.f;
        }
        if(forwardTip && !vent){
            memcpy(data.pose.y,forwardTip,3*sizeof(float));
            data.pose.z[0]=1;
            data.pose.z[1]=float(probe);
        }
        data.pose.z[3]=float(stride);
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
