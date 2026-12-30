#pragma once
#include <atomic>
#include <algorithm>
#include <format>
#include <Logging.h>
#include <mutex>
#include <fstream>
#include <filesystem>
#include <d3d11.h>
#include <wrl/client.h>
namespace BF2VR::FlashTrace {
// Bounded draw metadata and immediate vertex samples. Deferred contexts cannot be queried with Get calls.
struct Row {
    unsigned frame,kind,count,instances,start,first;
    int base;
    uintptr_t context,vs,ps,texture,buffer,target;
    unsigned stride,offset;
};
inline Row rows[32768];
inline std::mutex lock;
inline std::atomic<unsigned> frame{},shots{},flashes{};
inline unsigned used{},dropped{},sample{},remaining{};
inline bool suppressed{},ready{};
inline unsigned shotStart{},flashStart{};
struct IndirectRecord {unsigned frame,offset,vertices,instances,vertexStart,instanceStart;};
inline IndirectRecord records[32]{};
inline unsigned captured{},waitFrames{};
inline Microsoft::WRL::ComPtr<ID3D11Buffer> staging;
inline void CaptureArgs(ID3D11DeviceContext* ctx,ID3D11Buffer* args,UINT offset){
    if(!frame||!args||offset%4)return;
    std::lock_guard guard(lock);
    if(!frame||captured>=32)return;
    D3D11_BUFFER_DESC desc{};args->GetDesc(&desc);
    if(desc.ByteWidth<16||offset>desc.ByteWidth-16)return;
    if(!staging){
        Microsoft::WRL::ComPtr<ID3D11Device> device;ctx->GetDevice(&device);
        D3D11_BUFFER_DESC d{};d.ByteWidth=32*16;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        if(FAILED(device->CreateBuffer(&d,nullptr,&staging)))return;
    }
    D3D11_BOX range{offset,0,0,offset+16,1,1};
    ctx->CopySubresourceRegion(staging.Get(),0,16*captured,0,0,args,0,&range);
    records[captured++]={frame.load(),offset};
}
inline bool ReadArgs(ID3D11DeviceContext* ctx,UINT flags){
    if(!captured)return true;
    D3D11_MAPPED_SUBRESOURCE data{};
    if(FAILED(ctx->Map(staging.Get(),0,D3D11_MAP_READ,flags,&data)))return false;
    for(unsigned i=0;i<captured;++i){
        const auto* v=static_cast<const unsigned*>(data.pData)+4*i;
        auto& r=records[i];r.vertices=v[0];r.instances=v[1];r.vertexStart=v[2];r.instanceStart=v[3];
    }
    ctx->Unmap(staging.Get(),0);
    return true;
}
// Desktop vent sampling includes the scenery batches sharing the particle ring.
constexpr unsigned block=256*4*96;
inline bool ventMode{};
inline unsigned delayMs{};
inline Microsoft::WRL::ComPtr<ID3D11Buffer> vertices;
inline unsigned char bytes[96][block];
inline Row draws[96];
inline unsigned num{};
struct Aim {int eye;float x,y,z,u,v;float muzzle[3]{},spawn[3]{};bool located{};};
inline Aim aims[10];
inline unsigned captureProfile{};
inline void CaptureVertices(ID3D11DeviceContext* ctx,ID3D11Buffer* vb,const Row& r){
    if(!vb||r.kind!=2||r.instances!=1||r.base||r.first||(r.stride!=64&&r.stride!=96)||
       (!r.count||r.count%6||r.count>12288u)||r.start%6||r.offset%4)return;
    std::lock_guard guard(lock);
    if(!frame||frame!=r.frame||num>=96)return;
    if(!ventMode && captureProfile==23106 && r.count>90)return;
    // Sample the oversized particle ring during the first few visible frames.
    if(r.count>1536 && (ventMode || r.frame%10>4))return;
    if(!ventMode && r.stride==96 && r.count<=1536 && num>=8 && r.count>240)return;
    const UINT chunks=(r.count+1535)/1536;
    if(chunks>96-num)return;
    D3D11_BUFFER_DESC desc{};vb->GetDesc(&desc);
    const UINT length=r.count/6*4*r.stride;
    if(desc.ByteWidth<length||r.offset>desc.ByteWidth-length)return;
    if(!vertices){
        Microsoft::WRL::ComPtr<ID3D11Device> device;ctx->GetDevice(&device);
        D3D11_BUFFER_DESC d{};d.ByteWidth=sizeof(bytes);d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        if(FAILED(device->CreateBuffer(&d,nullptr,&vertices)))return;
    }
    for(UINT k=0;k<r.count;k+=1536){
        Row part=r;
        part.count=(std::min)(1536u,r.count-k);
        part.offset+=k/6*4*r.stride;
        part.start+=k;
        const UINT end=part.offset+part.count/6*4*r.stride;
        D3D11_BOX box{part.offset,0,0,end,1,1};
        ctx->CopySubresourceRegion(vertices.Get(),0,num*block,0,0,vb,0,&box);
        draws[num++]=part;
    }
}
inline bool ReadVertices(ID3D11DeviceContext* ctx,UINT flags){
    if(!num)return true;
    D3D11_MAPPED_SUBRESOURCE m{};
    if(FAILED(ctx->Map(vertices.Get(),0,D3D11_MAP_READ,flags,&m)))return false;
    for(unsigned i=0;i<num;++i)
        memcpy(bytes[i],static_cast<const char*>(m.pData)+i*block,draws[i].count/6*4*draws[i].stride);
    ctx->Unmap(vertices.Get(),0);
    return true;
}
struct MotionGate {
    uintptr_t weapon{};
    ULONGLONG at{};
    float x{},y{},z{};
    bool moving(uintptr_t id,ULONGLONG now,float a,float b,float c){
        const float dx=a-x,dy=b-y,dz=c-z;
        const bool result=id && id==weapon && now-at<=270 && dx*dx+dy*dy+dz*dz>.0025f;
        weapon=id;at=now;x=a;y=b;z=c;
        return result;
    }
};
inline bool BeginFlash(unsigned profile,uintptr_t weapon,float x,float y,float z){
    std::lock_guard guard(lock);
    static ULONGLONG last{};
    const auto now=GetTickCount64();
    static MotionGate gate;
    const bool moving=gate.moving(weapon,now,x,y,z);
    static unsigned perProfile{};
    if(ventMode||sample>=32 || waitFrames || ready || frame || now-last<350)return false;
    if(captureProfile!=profile){captureProfile=profile;perProfile=0;}
    if(perProfile>=3 || (!moving && perProfile>=1 && now-last<1400))return false;
    ++perProfile;
    last=now;
    num=used=dropped=captured=0;remaining=9;
    shotStart=shots;flashStart=flashes;
    suppressed=false;
    frame=++sample*10;
    return suppressed;
}

// Called from desktop Present only. Observe keys, leaving game input untouched.
inline void VentTick(bool down,bool baseline){
    static bool held{};
    static ULONGLONG began{};
    static unsigned next=6;
    constexpr unsigned delays[]={0,80,180,320,520,800};
    const auto now=GetTickCount64();
    const bool edge=(down||baseline)&&!held;
    held=down||baseline;
    if(edge && next==6){began=now;next=baseline?5:0;if(baseline)began-=800;}
    if(next>=6||now-began<delays[next])return;
    std::lock_guard guard(lock);
    if(frame||ready||waitFrames||sample>=32)return;
    ventMode=true;
    delayMs=unsigned(now-began);
    num=used=dropped=captured=0;remaining=1;
    shotStart=shots;flashStart=flashes;
    frame=++sample*10;
    ++next;
}
inline unsigned endShots{},endFlashes{};
inline thread_local uintptr_t deferredContext{},deferredTexture{};
inline void Bind(ID3D11DeviceContext* ctx,UINT first,UINT count,ID3D11ShaderResourceView* const* views){
    if(!frame.load(std::memory_order_relaxed)||first||!count)return;
    deferredContext=reinterpret_cast<uintptr_t>(ctx);
    deferredTexture=views?reinterpret_cast<uintptr_t>(views[0]):0;
}
inline void Draw(ID3D11DeviceContext* ctx,bool immediate,unsigned kind,unsigned count,unsigned instances,unsigned start,int base,unsigned first){
    auto f=frame.load(std::memory_order_relaxed);
    if(!f)return;
    Row r{f,kind,count,instances,start,first,base,reinterpret_cast<uintptr_t>(ctx)};
    if(immediate){
        using Microsoft::WRL::ComPtr;
        ComPtr<ID3D11BlendState> blend;
        ctx->OMGetBlendState(&blend,nullptr,nullptr);
        if(!blend)return;
        D3D11_BLEND_DESC desc{};blend->GetDesc(&desc);
        if(!desc.RenderTarget[0].BlendEnable)return;
        ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
        ComPtr<ID3D11ShaderResourceView> texture;ComPtr<ID3D11Buffer> vb;
        ComPtr<ID3D11RenderTargetView> target;
        ctx->VSGetShader(&vs,nullptr,nullptr);ctx->PSGetShader(&ps,nullptr,nullptr);
        ctx->PSGetShaderResources(0,1,&texture);ctx->OMGetRenderTargets(1,&target,nullptr);
        ctx->IAGetVertexBuffers(0,1,&vb,&r.stride,&r.offset);
        r.vs=(uintptr_t)vs.Get();r.ps=(uintptr_t)ps.Get();r.texture=(uintptr_t)texture.Get();
        CaptureVertices(ctx,vb.Get(),r);
        r.buffer=(uintptr_t)vb.Get();r.target=(uintptr_t)target.Get();
    }else if(deferredContext==r.context)r.texture=deferredTexture;
    std::lock_guard guard(lock);
    if(frame!=f)return;
    if(used<32768)rows[used++]=r;else ++dropped;
}
// Sample the corrected GPU buffer before the original draw restores the input.
inline void Corrected(ID3D11DeviceContext* ctx,UINT count){
    const auto f=frame.load();
    if(!f)return;
    Row r{f,2,count,1};
    Microsoft::WRL::ComPtr<ID3D11Buffer> vb;
    ctx->IAGetVertexBuffers(0,1,&vb,&r.stride,&r.offset);
    r.texture=~uintptr_t{};
    CaptureVertices(ctx,vb.Get(),r);
}
inline void Present(ID3D11DeviceContext* ctx,Aim aim){
    std::lock_guard guard(lock);
    if(waitFrames){
        if(ReadVertices(ctx,D3D11_MAP_FLAG_DO_NOT_WAIT)&&ReadArgs(ctx,D3D11_MAP_FLAG_DO_NOT_WAIT)){waitFrames=0;ready=true;}
        else if(!--waitFrames){num=captured=0;ready=true;}
        return;
    }
    if(!frame)return;
    aims[frame.load()%10]=aim;
    if(--remaining){++frame;return;}
    frame=0;endShots=shots;endFlashes=flashes;waitFrames=12;
}
inline void Save(const std::filesystem::path& folder){
    unsigned n{},batch{},lost{},s0{},s1{},f0{},f1{};
    {
        std::lock_guard guard(lock);
        if(!ready)return;
        n=used;batch=sample;lost=dropped;s0=shotStart;s1=endShots;f0=flashStart;f1=endFlashes;
    }
    // The render thread leaves the array untouched while ready is set.
    std::ofstream geo(folder/((ventMode?"VentGeometry":"FlashGeometry")+std::to_string(batch)+".csv"));
    geo.precision(9);
    geo<<"frame,texture,eye,x,y,z,u,v,vertex";
    for(int j=0;j<24;++j)geo<<",word"<<j;
    geo<<",draw,delayMs,profile,stride,located,mx,my,mz,sx,sy,sz,corrected";
    geo<<'\n';
    for(unsigned i=0;i<num;++i){
        const auto& r=draws[i];const auto& a=aims[r.frame%10];
        for(unsigned k=0;k<r.count/6*4;++k){
            unsigned words[24]{};memcpy(words,bytes[i]+k*r.stride,r.stride);
            geo<<r.frame<<','<<r.texture<<','<<a.eye<<','<<a.x<<','<<a.y<<','<<a.z<<','<<a.u<<','<<a.v<<','<<k;
            for(auto w:words)geo<<','<<w;
            geo<<','<<i<<','<<delayMs<<','<<captureProfile<<','<<r.stride<<','<<a.located;
            for(float v:a.muzzle)geo<<','<<v;
            for(float v:a.spawn)geo<<','<<v;
            geo<<','<<(r.texture==~uintptr_t{});
            geo<<'\n';
        }
    }
    geo.close();
    Logging::Log(std::format("[FLASH_GEOMETRY] batch={} draws={} saved={}",batch,num,!geo.fail()));
    std::ofstream args(folder/("FlashArgs"+std::to_string(batch)+".csv"));
    args<<"frame,offset,vertices,instances,vertexStart,instanceStart,suppressed\n";
    for(unsigned i=0;i<captured;++i){
        const auto& r=records[i];
        args<<r.frame<<','<<r.offset<<','<<r.vertices<<','<<r.instances<<','<<r.vertexStart<<','<<r.instanceStart<<','<<suppressed<<'\n';
    }
    args.close();
    Logging::Log(std::format("[FLASH_ARGS] batch={} records={} saved={}",batch,captured,!args.fail()));
    std::ofstream out(folder/("FlashDraw"+std::to_string(batch)+".csv"));
    out<<"frame,kind,count,instances,start,first,base,ctx,vs,ps,tex,vb,rt,stride,offset\n";
    for(unsigned i=0;i<n;++i){
        const auto& r=rows[i];
        out<<r.frame<<','<<r.kind<<','<<r.count<<','<<r.instances<<','<<r.start<<','<<r.first<<','<<r.base<<','<<r.context<<','<<r.vs<<','<<r.ps<<','<<r.texture<<','<<r.buffer<<','<<r.target<<','<<r.stride<<','<<r.offset<<'\n';
    }
    out.close();
    Logging::Log(std::format("[FLASH_DRAW] batch={} suppressed={} shots={}-{} flashes={}-{} rows={} dropped={} saved={}",batch,suppressed,s0,s1,f0,f1,n,lost,!out.fail()));
    std::lock_guard guard(lock);ready=false;
}
}
