#pragma once

#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <atomic>
#include <array>
#include <vector>
#include <mutex>
#include <istream>
#include <fstream>
#include <filesystem>
#include <CameraAnchor.h>
#include <PairCapture.h>
#include <InfantrySections.h>
#include <DirectXMath.h>
#include <DirectXPackedVector.h>

namespace BF2VR {
// Use the wrist transform for the Imperial glove's bind-pose fingers.
struct OpenGlove {
#ifdef BF2VR_DIAGNOSTICS
    static inline std::atomic_uint mode{};
#endif
    using Pose=std::array<DirectX::XMFLOAT3X4,24>;
    // Local joint pivots and axis-angle vectors fitted to the Imperial activation gesture.
    static Pose Curl(float pressure,bool droid=false) {
        using namespace DirectX;
        struct Joint {int parent;float x,y,z,rx,ry,rz;};
        static constexpr Joint joints[]{
            {-1,0.466272f,1.102614f,0.239640f,-0.058372f,-0.027694f,0.036080f},
            {0,0.527800f,1.072285f,0.279748f,0.621298f,-0.177924f,-0.727691f},
            {1,0.536547f,1.033420f,0.298737f,0.398003f,-0.068067f,-0.406946f},
            {2,0.534669f,1.003074f,0.301976f,0.632589f,-0.108186f,-0.646802f},
            {3,0.000000f,-0.000000f,0.000000f,-0.000000f,0.000000f,-0.000000f},
            {-1,0.463400f,1.089747f,0.246938f,-0.093697f,-0.065813f,0.075901f},
            {5,0.535367f,1.073080f,0.270769f,0.369516f,-0.378840f,-0.819838f},
            {6,0.539797f,1.033451f,0.287090f,0.257493f,-0.027107f,-0.475201f},
            {7,0.538634f,1.012490f,0.287656f,0.384322f,-0.040458f,-0.709263f},
            {8,0.000000f,0.000000f,-0.000000f,-0.000000f,-0.000000f,0.000000f},
            {-1,0.465810f,1.070713f,0.224489f,0.039989f,0.107579f,0.010133f},
            {10,0.517127f,1.083636f,0.298144f,0.577238f,0.010297f,-0.158491f},
            {11,0.525623f,1.035929f,0.318853f,1.093393f,-0.420699f,-0.470828f},
            {12,0.519643f,1.011162f,0.327096f,0.532426f,-0.204859f,-0.229269f},
            {13,0.000000f,0.000000f,-0.000000f,-0.000000f,-0.000000f,0.000000f},
            {-1,0.474508f,1.060232f,0.214385f,0.003107f,-0.095025f,-0.019466f},
            {15,0.457090f,1.101248f,0.278042f,0.216321f,0.179614f,0.278633f},
            {16,0.444988f,1.071325f,0.303338f,0.713096f,0.617052f,0.995900f},
            {17,0.000000f,0.000000f,-0.000000f,0.000000f,0.000000f,0.000000f},
            {-1,0.503663f,1.084793f,0.205738f,-0.014450f,0.033382f,0.019499f},
            {19,0.526511f,1.075150f,0.285691f,0.634276f,-0.159490f,-0.411795f},
            {20,0.533286f,1.033922f,0.307658f,0.761477f,-0.280464f,-0.590591f},
            {21,0.528977f,1.003335f,0.316629f,0.677857f,-0.249666f,-0.525736f},
            {22,-0.000000f,-0.000000f,0.000000f,0.000000f,-0.000000f,-0.000000f},
        };
        // B1 has three two-link fingers, separated by unused tip slots.
        static constexpr Joint mechanical[]{
            {-1,.757f,1.409f,-.106f,0,-.149f,-.806f},
            {0,.833f,1.407f,-.100f,-.061f,-.319f,-1.764f},
            {1,0,0,0,0,0,0},
            {-1,.758f,1.418f,-.057f,.016f,-.065f,-.311f},
            {3,.834f,1.413f,-.062f,-.052f,-.322f,-1.813f},
            {4,0,0,0,0,0,0},
            {-1,.754f,1.411f,-.031f,-1.231f,.146f,-1.143f},
            {6,.773f,1.377f,-.034f,-.352f,.020f,.606f}
        };
        const float amount=std::isfinite(pressure)?std::clamp((pressure-.04f)/.92f,0.f,1.f):0.f;
        XMMATRIX chain[24];
        Pose pose{};
        for(int i=0;i<(droid?8:24);++i){
            const auto& j=droid?mechanical[i]:joints[i];
            auto axis=XMVectorSet(j.rx,j.ry,j.rz,0);
            float angle=XMVectorGetX(XMVector3Length(axis));
            auto local=XMMatrixIdentity();
            if(angle>0 && amount>0)
                local=XMMatrixTranslation(-j.x,-j.y,-j.z)*XMMatrixRotationAxis(axis,angle*amount)*XMMatrixTranslation(j.x,j.y,j.z);
            chain[i]=j.parent<0?local:local*chain[j.parent];
            XMStoreFloat3x4(&pose[i],chain[i]);
        }
        return pose;
    }
    template<class Draw> static void Run(ID3D11Device* device,ID3D11DeviceContext* ctx,Draw&& draw,float pressure=0,bool right=false,bool droid=false) {
        using Microsoft::WRL::ComPtr;
        ComPtr<ID3D11ShaderResourceView> instance,palette;
        ctx->VSGetShaderResources(0,1,&instance);ctx->VSGetShaderResources(2,1,&palette);
        if(!instance || !palette){draw();return;}
        D3D11_SHADER_RESOURCE_VIEW_DESC a{},b{};
        instance->GetDesc(&a);palette->GetDesc(&b);
        if(a.ViewDimension!=D3D11_SRV_DIMENSION_BUFFER || a.Format!=DXGI_FORMAT_R32G32B32A32_FLOAT ||
           a.Buffer.NumElements<13 || b.ViewDimension!=D3D11_SRV_DIMENSION_BUFFER || b.Format!=DXGI_FORMAT_UNKNOWN ||
           b.Buffer.NumElements<186 || b.Buffer.NumElements>524288){draw();return;}
        ComPtr<ID3D11Resource> pr;
        palette->GetResource(&pr);
        ComPtr<ID3D11Buffer> src;
        if(FAILED(pr.As(&src))){draw();return;}
        D3D11_BUFFER_DESC d{};src->GetDesc(&d);
        if(d.StructureByteStride!=16){draw();return;}
        static ComPtr<ID3D11Buffer> copy;
        static ComPtr<ID3D11ShaderResourceView> view;
        static ComPtr<ID3D11ComputeShader> shader;
        static ComPtr<ID3D11UnorderedAccessView> target;
        static ComPtr<ID3D11Buffer> fingers;
        if(!fingers){
            D3D11_BUFFER_DESC desc{};desc.ByteWidth=sizeof(Pose)+16;desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
            if(FAILED(device->CreateBuffer(&desc,nullptr,&fingers))){draw();return;}
        }
        static UINT capacity=0;
        if(!shader){
            const char code[]=R"(
Buffer<float4> instanceData:register(t0);
StructuredBuffer<float4> bones:register(t1);
RWStructuredBuffer<float4> result:register(u0);
cbuffer Fingers:register(b0){float4 joint[72];uint wristIndex;uint jointCount;};
[numthreads(72,1,1)]
void CS(uint i:SV_GroupIndex){
    uint n,stride;bones.GetDimensions(n,stride);
    uint base=asuint(instanceData[12].x);
    if(i>=jointCount*3)return;
    uint end=(wristIndex+1+jointCount)*3;
    if(n<end || base>n-end)return;
    float4 wrist=bones[base+wristIndex*3+i%3];
    uint k=(i/3)*3;
    result[base+(wristIndex+1)*3+i]=wrist.x*joint[k]+wrist.y*joint[k+1]+wrist.z*joint[k+2]+float4(0,0,0,wrist.w);
})";
            ComPtr<ID3DBlob> blob;
            if(FAILED(D3DCompile(code,sizeof(code)-1,nullptr,nullptr,nullptr,"CS","cs_5_0",0,0,&blob,nullptr)) ||
               FAILED(device->CreateComputeShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&shader))){draw();return;}
        }
        if(!view || !target || capacity!=b.Buffer.NumElements){
            capacity=b.Buffer.NumElements;
            view.Reset();target.Reset();copy.Reset();
            D3D11_BUFFER_DESC desc{};desc.ByteWidth=capacity*16;desc.StructureByteStride=16;
            desc.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
            if(FAILED(device->CreateBuffer(&desc,nullptr,&copy)) ||
               FAILED(device->CreateShaderResourceView(copy.Get(),nullptr,&view)) ||
               FAILED(device->CreateUnorderedAccessView(copy.Get(),nullptr,&target))){draw();return;}
        }
        ComPtr<ID3D11DeviceContext1> c;
        ComPtr<ID3D11Device1> dev;
        static ComPtr<ID3DDeviceContextState> state;
        if(FAILED(ctx->QueryInterface(IID_PPV_ARGS(&c))) || FAILED(device->QueryInterface(IID_PPV_ARGS(&dev)))){draw();return;}
        const auto level=device->GetFeatureLevel();D3D_FEATURE_LEVEL chosen{};
        if(!state && FAILED(dev->CreateDeviceContextState(0,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device),&chosen,&state))){draw();return;}
        ComPtr<ID3DDeviceContextState> old;
        c->SwapDeviceContextState(state.Get(),&old);
        UINT left=16*b.Buffer.FirstElement;
        D3D11_BOX box{left,0,0,left+16*capacity,1,1};
        c->CopySubresourceRegion(copy.Get(),0,0,0,0,src.Get(),0,&box);
        ID3D11ShaderResourceView* inputs[]{instance.Get(),palette.Get()};
        auto* uav=target.Get();
        struct Constants {Pose pose;UINT wrist,jointCount,pad[2];};
        Constants pose{Curl(pressure,droid),droid?(right?48u:33u):(right?83u:37u),droid?8u:24u,{}};
        static_assert(sizeof(Constants)==sizeof(Pose)+16);
        if(right)for(auto& m:pose.pose){
            // Reflect the joint chain across the character's sagittal plane.
            m._12=-m._12;m._13=-m._13;m._14=-m._14;
            m._21=-m._21;m._31=-m._31;
        }
        c->UpdateSubresource(fingers.Get(),0,nullptr,&pose,0,0);
        auto* params=fingers.Get();c->CSSetConstantBuffers(0,1,&params);
        c->CSSetShader(shader.Get(),nullptr,0);c->CSSetShaderResources(0,2,inputs);
        c->CSSetUnorderedAccessViews(0,1,&uav,nullptr);c->Dispatch(1,1,1);
        inputs[0]=inputs[1]=nullptr;uav=nullptr;
        c->CSSetUnorderedAccessViews(0,1,&uav,nullptr);c->CSSetShaderResources(0,2,inputs);
        c->SwapDeviceContextState(old.Get(),nullptr);
        auto* modified=view.Get();auto* native=palette.Get();
        c->VSSetShaderResources(2,1,&modified);
        draw();
        c->VSSetShaderResources(2,1,&native);
    }
};
#ifdef BF2VR_DIAGNOSTICS
// Session-local desktop test. Never select a mesh by triangle count alone.
struct VisibilityProbe {
    struct Part {
        unsigned count,start;
        uintptr_t vs,vb,ib;
        bool operator==(const Part&) const = default;
    };
    std::array<Part,16> parts{};
    unsigned size=0;
    std::mutex mutex;
    std::atomic<ULONGLONG> deadline{0};
    std::atomic<unsigned> hits{0};
    bool Start(std::istream& input,ULONGLONG now) {
        std::lock_guard lock(mutex);
        deadline=0;size=0;hits=0;
        unsigned n=0;
        if(!(input>>n)||!n||n>parts.size())return false;
        for(unsigned i=0;i<n;++i) {
            auto& p=parts[i];
            if(!(input>>p.count>>p.start>>p.vs>>p.vb>>p.ib)||!p.count||!p.vs||!p.vb||!p.ib)return false;
        }
        size=n;deadline=now+4000;return true;
    }
    bool Matches(const Part& part,ULONGLONG now) const {
        if(now>=deadline)return false;
        for(unsigned i=0;i<size;++i)if(parts[i]==part)return true;
        return false;
    }
    bool Hide(ID3D11DeviceContext* ctx,unsigned count,unsigned start) {
        if(!deadline.load(std::memory_order_relaxed))return false;
        std::lock_guard lock(mutex);
        if(GetTickCount64()>=deadline)return false;
        unsigned i=0;
        while(i<size && (parts[i].count!=count || parts[i].start!=start))++i;
        if(i==size)return false;
        Microsoft::WRL::ComPtr<ID3D11VertexShader> vs;
        Microsoft::WRL::ComPtr<ID3D11Buffer> vb,ib;
        UINT stride=0,offset=0;DXGI_FORMAT format{};
        ctx->VSGetShader(&vs,nullptr,nullptr);
        ctx->IAGetVertexBuffers(0,1,&vb,&stride,&offset);
        ctx->IAGetIndexBuffer(&ib,&format,&offset);
        if(!Matches({count,start,reinterpret_cast<uintptr_t>(vs.Get()),
            reinterpret_cast<uintptr_t>(vb.Get()),reinterpret_cast<uintptr_t>(ib.Get())},GetTickCount64()))return false;
        ++hits;return true;
    }
};
inline VisibilityProbe visibilityProbe;
#endif

// Calibrate the grip relative to the centre of the head, then express the
// same rigid motion about each eye so rotation does not change stereo spacing.
struct GripProfiles {
    // Stable primary draw IDs, in faction and infantry class order.
    static constexpr unsigned ids[]={26481,35433,13437,30393,18468,23106,14919,51315,
        34788,29769,22536,26508,46089,41955,28506,41799,42204,37932,15999,57507,
        16401,46443,15285,16620,
        3636,10992,11970,15348,15522,16308,21666,25308,25551,25833,28020,28839,41025,20829,30225};
    static constexpr int count=std::size(ids);
    static inline std::atomic_int active{-1};
    static inline std::atomic<uint64_t> values[count]{};
    static inline std::atomic_int status{0};
    using Trim=std::array<int,6>; // 5 mm / 1 degree increments
    static int Find(unsigned id) {
        for(int i=0;i<count;++i)if(ids[i]==id)return i;
        return -1;
    }
    // Absolute F7 trims. Saved profiles override these without adding them twice.
    static Trim Default(int i) {
        if(i<0 || i>=count)return {};
        switch(ids[i]) {
        case 37932:return {0,-2,2};
        case 3636:return {0,-3,2};
        case 15348:return {0,-1,-1};
        case 21666:return {0,-2,0};
        case 25551:return {0,-2,2};
        case 25833:return {0,3,0};
        case 28020:return {0,-2,-1};
        case 35433:return {0,-1,-1};
        case 30393:return {0,-1,-2};
        case 14919:return {0,-2,4};
        case 51315:return {0,-2,-3};
        case 34788:return {0,2,2};
        case 29769:return {0,2,4};
        case 15999:return {0,-1,-1};
        case 57507:return {0,-1,0};
        case 46443:return {0,0,-2};
        default:return {};
        }
    }
    static const wchar_t* WeaponName(int i) {
        if(i<0 || i>=count)return nullptr;
        switch(ids[i]) {
        case 3636:return L"Blurrg-1120";
        case 10992:return L"DL-18";
        case 11970:return L"SE-44C";
        case 15348:return L"S-5";
        case 15522:return L"IQA-11";
        case 16308:return L"A280";
        case 16401:return L"EL-16HFE";
        case 21666:return L"E-11D";
        case 23106:return L"DC-15LE";
        case 25308:return L"NT-242";
        case 25551:return L"T-21";
        case 25833:return L"Cycler Rifle";
        case 28020:return L"TL-50";
        case 28839:return L"CR-2";
        case 37932:return L"FWMB-10K";
        case 20829:return L"Vanguard";
        case 30225:return L"Scan Dart";
        case 41025:return L"A280-CFE";
        default:return nullptr;
        }
    }
    static Trim Read(int i) {
        Trim t{};
        if(i<0 || i>=count)return t;
        const auto bits=values[i].load();
        for(int j=0;j<6;++j)t[j]=int(int8_t(bits>>(8*j)));
        return t;
    }
    static void Set(int i,Trim t) {
        uint64_t bits=0;
        for(int j=0;j<6;++j)bits|=uint64_t(uint8_t(std::clamp(t[j],-60,60)))<<(8*j);
        values[i]=bits;
    }
    static void Adjust(int i,int axis,int step) {
        if(i<0 || i>=count || axis<0 || axis>=6)return;
        auto t=Read(i);t[axis]=step?t[axis]+step:Default(i)[axis];
        Set(i,t);status=1;
    }
    static void Load(const std::filesystem::path& path) {
        for(int i=0;i<count;++i)Set(i,Default(i));
        std::ifstream in(path);unsigned id;Trim t{};
        while(in>>id>>t[0]>>t[1]>>t[2]>>t[3]>>t[4]>>t[5]) {
            const int i=Find(id);if(i>=0)Set(i,t);
        }
    }
    static void Save(const std::filesystem::path& path) {
        if(status.exchange(0)!=1)return;
        auto temp=path;temp+=L".tmp";
        std::ofstream out(temp);
        for(int i=0;i<count;++i) {
            auto t=Read(i);if(t==Default(i))continue;
            out<<ids[i];for(auto n:t)out<<' '<<n;
            out<<'\n';
        }
        out.close();
        if(!out || !MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING)) {
            int expected=0;status.compare_exchange_strong(expected,-1);
        }
    }
    static Matrix4 Transform(Vec4 pivot,const Trim& t) {
        using namespace DirectX;
        XMFLOAT4 q;
        XMStoreFloat4(&q,XMQuaternionRotationRollPitchYaw(XMConvertToRadians(float(t[3])),
            XMConvertToRadians(float(-t[4])),XMConvertToRadians(float(-t[5]))));
        XrView v{XR_TYPE_VIEW};v.pose.orientation={q.x,q.y,q.z,q.w};
        v.pose.position={pivot.x+.005f*t[0],pivot.y+.005f*t[1],pivot.z-.005f*t[2]};
        return fromOpenXR(v);
    }
};
struct LeftGloveTrim {
    static constexpr int defaults[]{-10,0,101,1,-19,2};
    static inline std::atomic_int degrees[3]{},millimetres[3]{};
    static Matrix4 Apply(const Matrix4& grip) {
        return ComposeRigid(grip,GripProfiles::Transform({
            .001f*millimetres[0].load(),.001f*millimetres[1].load(),-.001f*millimetres[2].load(),1},
            {0,0,0,degrees[0].load(),degrees[1].load(),degrees[2].load()}));
    }
};
struct RightGloveTrim {
    static constexpr int defaults[2][6]={{-10,26,-130,-1,-18,-2},{0,0,0,0,0,-56}};
    static inline std::atomic_int values[2][6]={{-10,26,-130,-1,-18,-2},{0,0,0,0,0,-56}};
    static Matrix4 Transform(bool equipped) {
        auto& v=values[equipped];
        return GripProfiles::Transform({.001f*v[3],.001f*v[4],-.001f*v[5],1},
            {0,0,0,v[0].load(),v[1].load(),v[2].load()});
    }
};
// Body-relative OpenXR metres, independent of game camera pitch and world scale.
// Match QuestAbilities: 1 = left, 2 = right, 3 = middle.
struct AbilityGrab {
    bool armed=false,consumed=false;
    static int Zone(const Matrix4& head,Vec4 hand) {
        if(!ValidRigid(head))return 0;
        const float len=std::hypot(head.z.x,head.z.z);
        if(len<.15f)return 0;
        const float dx=hand.x-head.o.x,dz=hand.z-head.o.z;
        const float x=(dx*head.z.z-dz*head.z.x)/len;
        const float forward=-(dx*head.z.x+dz*head.z.z)/len;
        const float down=head.o.y-hand.y;
        if(down>=.48f && down<=.94f && std::abs(x)>=.10f && std::abs(x)<=.46f &&
           forward>=-.22f && forward<=.24f)return x<0?1:2;
        if(down>=.17f && down<.48f && std::abs(x)<=.17f &&
           forward>=-.06f && forward<=.27f)return 3;
        return 0;
    }
    int Update(bool active,const Matrix4& head,Vec4 hand,float pressure,bool reserved=false) {
        if(!active || !std::isfinite(pressure)){armed=consumed=false;return 0;}
        if(pressure<.3f){armed=true;consumed=false;return 0;}
        if(!armed || pressure<.65f)return 0;
        armed=false;
        const int slot=reserved?0:Zone(head,hand);
        consumed=slot!=0;
        return slot;
    }
};
struct ShoulderSlot {
    bool equipped=false,armed=false;
    uint64_t since=0,last=0;
    uintptr_t player=0;
    void Begin(uintptr_t id){
        if(id && player!=id){*this={};player=id;}
    }
    bool Update(bool active,const Matrix4& head,Vec4 hand,float grip,uint64_t now){
        if(!active || !ValidRigid(head) || !std::isfinite(grip)){
            armed=false;since=0;return false;
        }
        if(now-last>160)since=0;
        last=now;
        if(grip<.3f){armed=true;since=0;return false;}
        const float len=std::hypot(head.z.x,head.z.z);
        if(!armed || len<.25f || grip<.65f){since=0;return false;}
        const float dx=hand.x-head.o.x,dz=hand.z-head.o.z;
        const float x=(dx*head.z.z-dz*head.z.x)/len;
        const float z=(dx*head.z.x+dz*head.z.z)/len;
        const float y=hand.y-head.o.y;
        if(!(x>.09f && x<.51f && y>-.27f && y<.24f && z>-.12f && z<.35f)){
            since=0;return false;
        }
        if(!since)since=now;
        if(now-since<120)return false;
        armed=false;since=0;equipped=!equipped;return true;
    }
};
struct SupportGrip {
    bool held=false;
    bool Update(bool eligible,float pressure,const Matrix4& weapon,const Matrix4& palm,float units) {
        if(!eligible || !std::isfinite(pressure) || pressure<(held?.25f:.60f))return held=false;
        // Imperial E-11 support palm in main-grip space, measured on the stock pose.
        auto p=ComposeRigid(InverseRigid(weapon),palm).o;
        p.x-=.001f;p.y-=.013f;p.z+=.235f;
        const float radius=(held?.19f:.105f)*units;
        return held=p.x*p.x+p.y*p.y+p.z*p.z<=radius*radius;
    }
};
struct WeaponMotion {
    GripProfiles::Trim profile{};
    Matrix4 reference{},filtered{};
    XrTime lastTime=0;
    bool calibrated=false;
    SupportGrip support;
    enum Mode : unsigned { MirrorX=1, TranslationOnly=2, Raw=4, FixedPivot=8, Absolute=16, PreserveOrigin=32, ModelGrip=64, WorldProjection=128, ControllerOrientation=256 };
    unsigned pairMode=0;
    Vec4 pivot{};
    // Camera-local grip in centimetres. Pack the three settings for atomic stereo updates.
    static unsigned Pack(int x,int y,int z) {
        return unsigned(x+128)|(unsigned(y+128)<<8)|(unsigned(z+128)<<16);
    }
    static inline std::atomic<unsigned> pivotCm{Pack(12,-14,-24)};
    static Vec4 Pivot(unsigned packed) {
        auto metres=[packed](int n){return (int((packed>>n)&255)-128)*.01f;};
        return {metres(0),metres(8),metres(16),1};
    }
    static inline std::atomic<unsigned> requestedMode{0};
    static Matrix4 Smooth(const Matrix4& previous,const Matrix4& next,float dt,bool braced=false) {
        using namespace DirectX;
        auto orientation=[](const Matrix4& m) {
            XMMATRIX r(m.x.x,m.x.y,m.x.z,0,m.y.x,m.y.y,m.y.z,0,
                       m.z.x,m.z.y,m.z.z,0,0,0,0,1);
            return XMQuaternionNormalize(XMQuaternionRotationMatrix(r));
        };
        const auto a=orientation(previous),b=orientation(next);
        const float dot=std::abs(XMVectorGetX(XMVector4Dot(a,b)));
        const float angle=2.f*std::acos(dot>1.f?1.f:dot);
        // Do not let lateral hand movement change the wrist damping.
        const float tau=.018f+.045f/(1.f+angle*5.f)
            +(braced?.075f/(1.f+angle*angle*625.f):0.f);
        const float gain=1.f-std::exp(-dt/tau);
        XMFLOAT4 q;
        XMStoreFloat4(&q,XMQuaternionNormalize(XMQuaternionSlerp(a,b,gain)));
        XrView v{XR_TYPE_VIEW};
        v.pose.orientation={q.x,q.y,q.z,q.w};
        v.pose.position={next.o.x,next.o.y,next.o.z};
        return fromOpenXR(v);
    }
    bool Sample(Matrix4 head,Matrix4 eye,Matrix4 grip,float scale,Matrix4& delta,XrTime time=0) {
        if(!ValidRigid(head)||!ValidRigid(eye)||!ValidRigid(grip)||
           !std::isfinite(scale)||scale<.5f||scale>2.f)return false;
        auto local=ComposeRigid(InverseRigid(head),grip);
        if(!ValidRigid(local)||std::abs(local.o.x)>1.3f||std::abs(local.o.y)>1.5f||
           std::abs(local.o.z)>1.3f)return false;
        if(!calibrated){reference=local;filtered=local;calibrated=true;lastTime=0;}
        // One filtered rigid pose per stereo pair, including wrist rotation.
        if(!time || time!=lastTime) {
            const unsigned nextMode=requestedMode.load();
            if((nextMode^pairMode)&Absolute) {lastTime=0;reference=local;}
            pairMode=nextMode;
            pivot=Pivot(pivotCm.load());
            profile=GripProfiles::Read(GripProfiles::active.load());
            // Filter physical motion in tracking space so head turns have no filter lag.
            const auto sample=(pairMode&Absolute)?grip:local;
            if((pairMode&Raw) || !time || !lastTime || time<lastTime || time-lastTime>150000000)
                filtered=sample;
            else {
                const float dt=float(time-lastTime)*1e-9f;
                const auto prev=filtered.o;
                filtered=Smooth(filtered,sample,dt,support.held);
                if(pairMode&Absolute) {
                    const float x=sample.o.x-prev.x,y=sample.o.y-prev.y,z=sample.o.z-prev.z;
                    const float distance=std::sqrt(x*x+y*y+z*z);
                    const float tau=.008f+.045f/(1.f+distance*distance*2500.f)
                        +(support.held?.035f/(1.f+distance*distance*10000.f):0.f);
                    const float k=1.f-std::exp(-dt/tau);
                    filtered.o={prev.x+x*k,prev.y+y*k,prev.z+z*k,1};
                }
            }
            lastTime=time;
        }
        local=(pairMode&Absolute)?ComposeRigid(InverseRigid(head),filtered):filtered;
        if(pairMode&MirrorX)local.o.x=2*reference.o.x-local.o.x;
        if(pairMode&TranslationOnly) {
            local.x=reference.x;local.y=reference.y;local.z=reference.z;
        }
        auto offset=ComposeRigid(InverseRigid(head),eye);
        auto neutral=reference;
        if(pairMode&Absolute) {
            // Native grip anchor maps directly to the physical controller, even on the desk.
            if(pairMode&ModelGrip) {
                // The shader already subtracts the animated grip in each eye.
                // Map the absolute target directly into eye space. Conjugating
                // by the eye offset would rotate the stereo baseline with the gun.
                auto target=filtered;
                // Optional controller-local trim in metres, shared by both eyes.
                if(pairMode&FixedPivot) {
                    auto trim=GripProfiles::Transform(pivot,profile);
                    target=ComposeRigid(target,trim);
                }
                delta=ComposeRigid(InverseRigid(eye),target);
                delta.o.x*=scale;delta.o.y*=scale;delta.o.z*=scale;
                return ValidRigid(delta);
            }
            neutral={{1,0,0,0},{0,1,0,0},{0,0,1,0},pivot};
        } else if(pairMode&FixedPivot) {
            // Move the virtual grip by the measured displacement. Rotation alone
            // leaves this point fixed regardless of the user's initial reach.
            local.o={pivot.x+(local.o.x-reference.o.x),pivot.y+(local.o.y-reference.o.y),
                     pivot.z+(local.o.z-reference.o.z),1};
            neutral.o=pivot;
        }
        auto motion=ComposeRigid(local,InverseRigid(neutral));
        delta=ComposeRigid(InverseRigid(offset),ComposeRigid(motion,offset));
        delta.o.x*=scale;delta.o.y*=scale;delta.o.z*=scale;
        return ValidRigid(delta);
    }
};
class WeaponProbe {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D11DeviceContext1> ctx;
    Ptr<ID3DDeviceContextState> state;
    Ptr<ID3D11ComputeShader> shader;
    Ptr<ID3D11GeometryShader> palmCapture;
    Ptr<ID3D11Buffer> palmBuffer;
    Ptr<ID3D11ShaderResourceView> palmView;
    Ptr<ID3D11Buffer> output,constant,params;
    Matrix4 motion{{1,0,0,0},{0,1,0,0},{0,0,1,0},{-.06f,0,0,1}};
    bool dirty=true,wasHidden=false;
    Ptr<ID3D11UnorderedAccessView> view;
    unsigned draws=0,armDraws=0,extraDraws=0,inspected=0;
public:
    static inline std::atomic<ULONGLONG> until{0};
    static inline std::atomic_bool requested=false,hideArms=false;
    // Desktop isolation probe. Only count/start pairs that passed the arm layout filter.
    static inline std::atomic_uint armSelection{0};
    static inline unsigned armSections[16]{},armCount=0;
    static bool IsolateArm(unsigned count,unsigned start,unsigned selection) {
        if(!selection)return false;
        const unsigned key=(count<<16)|start;
        unsigned i=0;
        while(i<armCount && armSections[i]!=key)++i;
        if(i==armCount && armCount<16)armSections[armCount++]=key;
        return i<16 && selection==i+1;
    }
    // Keep surfaces intact. Use draw order only to label the two anchor surfaces.
    static unsigned GroupHands(std::vector<unsigned short>& ids,unsigned& components,
                               const std::vector<Vec4>* positions=nullptr,unsigned* moved=nullptr) {
        if(moved)*moved=0;
        components=0;
        if(ids.empty() || ids.size()%3)return 0;
        std::vector<unsigned> parent(65536),votes(65536),total(65536);
        for(auto id:ids)parent[id]=id;
        auto root=[&](unsigned v){
            while(parent[v]!=v){parent[v]=parent[parent[v]];v=parent[v];}
            return v;
        };
        for(size_t i=0;i<ids.size();i+=3){
            const auto r=root(ids[i]);
            parent[root(ids[i+1])]=r;
            parent[root(ids[i+2])]=r;
        }
        for(size_t i=0;i<ids.size();i+=3){
            auto r=root(ids[i]);
            if(!total[r]++)++components;
            if(i<ids.size()/2)++votes[r];
        }
        if(positions && positions->size()>*std::max_element(ids.begin(),ids.end())){
            std::vector<Vec4> centers(65536);
            std::vector<unsigned> roots;
            for(auto id:ids){
                const auto r=root(id);
                auto& c=centers[r];
                if(!c.w)roots.push_back(r);
                const auto& v=(*positions)[id];
                c.x+=v.x;c.y+=v.y;c.z+=v.z;c.w++;
            }
            unsigned anchors[2]{},largest[2]{};
            for(auto r:roots){
                auto& c=centers[r];c.x/=c.w;c.y/=c.w;c.z/=c.w;
                const int side=votes[r]*2<total[r];
                if(total[r]>largest[side]){anchors[side]=r;largest[side]=total[r];}
            }
            auto distance=[](Vec4 a,Vec4 b){
                float x=a.x-b.x,y=a.y-b.y,z=a.z-b.z;
                return x*x+y*y+z*z;
            };
            const auto a=centers[anchors[0]],b=centers[anchors[1]];
            if(largest[0] && largest[1] && distance(a,b)>.0025f){
                for(auto r:roots){
                    const float da=distance(centers[r],a),db=distance(centers[r],b);
                    if(std::min(da,db)>.8f*std::max(da,db))continue;
                    if(moved && (da>db)!=(votes[r]*2<total[r]))++*moved;
                    votes[r]=da>db?0:total[r];
                }
            }
        }
        std::vector<unsigned short> ordered;
        ordered.reserve(ids.size());
        unsigned split=0;
        for(int side=0;side<2;++side){
            for(size_t i=0;i<ids.size();i+=3){
                const auto r=root(ids[i]);
                if((votes[r]*2<total[r])==side)
                    ordered.insert(ordered.end(),ids.begin()+i,ids.begin()+i+3);
            }
            if(!side)split=static_cast<unsigned>(ordered.size());
        }
        if(!split || split==ids.size())return 0;
        ids.swap(ordered);
        return split;
    }
    // Classify triangles in the shared infantry bind pose. Positive X is
    // the left glove. Cut at the wrist even on connected sleeve meshes.
    static unsigned SplitPalms(std::vector<unsigned short>& ids,const std::vector<Vec4>& positions) {
        if(ids.empty() || ids.size()%3)return 0;
        std::vector<unsigned short> sides[2];
        for(size_t i=0;i<ids.size();i+=3){
            Vec4 c{};
            for(unsigned k=0;k<3;++k){
                const auto id=ids[i+k];
                if(id>=positions.size())return 0;
                const auto& v=positions[id];
                c.x+=v.x/3;c.y+=v.y/3;c.z+=v.z/3;
            }
            const float x=std::abs(c.x)-.466f,y=c.y-1.09f,z=c.z-.235f;
            if(x*x+y*y+z*z>.205f*.205f || .65f*x-.36f*y+.67f*z<-.017f)continue;
            auto& side=sides[c.x<0];
            side.insert(side.end(),ids.begin()+i,ids.begin()+i+3);
        }
        const auto a=sides[0].size(),b=sides[1].size();
        if(std::min(a,b)<300 || std::max(a,b)>2*std::min(a,b))return 0;
        ids.swap(sides[0]);
        ids.insert(ids.end(),sides[1].begin(),sides[1].end());
        return static_cast<unsigned>(a);
    }
    // Rebel gloves are a separate float3 stream. Clone gauntlets share
    // the sleeve stream, but each plate is rigidly bound to one wrist.
    static unsigned SplitDroid(std::vector<unsigned short>& ids,const std::vector<unsigned char>& bytes,size_t offset) {
        if(offset>bytes.size() || ids.size()%3)return 0;
        std::vector<unsigned short> sides[2];
        for(size_t i=0;i<ids.size();i+=3) {
            unsigned mask=0;
            for(int k=0;k<3;++k) {
                if(ids[i+k]>=(bytes.size()-offset)/44)return 0;
                auto v=bytes.data()+offset+44*ids[i+k];
                unsigned short joint{};memcpy(&joint,v+14,2);
                if(v[19]!=255)return 0;
                mask|=joint>=33 && joint<=41?1:joint>=48 && joint<=56?2:4;
            }
            if(mask==1 || mask==2)sides[mask-1].insert(sides[mask-1].end(),ids.begin()+i,ids.begin()+i+3);
        }
        if(sides[0].empty() || sides[0].size()!=sides[1].size())return 0;
        ids.swap(sides[0]);ids.insert(ids.end(),sides[1].begin(),sides[1].end());
        return static_cast<unsigned>(sides[1].size());
    }
    static unsigned SplitWristSection(std::vector<unsigned short>& ids,
            const std::vector<unsigned char>& bytes,size_t offset,unsigned stride) {
        if((stride!=44 && stride!=64) || ids.empty() || ids.size()%3 || offset>bytes.size())return 0;
        std::vector<unsigned short> sides[2];
        for(size_t i=0;i<ids.size();i+=3) {
            unsigned mask=0;
            for(size_t j=i;j<i+3;++j) {
                if(ids[j]>=(bytes.size()-offset)/stride)return 0;
                auto* v=bytes.data()+offset+size_t(ids[j])*stride;
                if(stride==44) {
                    unsigned short joint{};memcpy(&joint,v+14,2);
                    mask|=v[19]!=255?4:joint==37?1:joint==83?2:4;
                } else {
                    float x{};memcpy(&x,v,4);
                    if(!(std::abs(x)>.3f && std::abs(x)<.7f))return 0;
                    mask|=x>0?1:2;
                }
            }
            if(mask==1 || mask==2)sides[mask-1].insert(sides[mask-1].end(),ids.begin()+i,ids.begin()+i+3);
        }
        if(sides[0].empty() || sides[0].size()!=sides[1].size() ||
           (stride==64 && sides[0].size()*2!=ids.size()))return 0;
        ids.swap(sides[0]);
        ids.insert(ids.end(),sides[1].begin(),sides[1].end());
        return static_cast<unsigned>(sides[1].size());
    }
    // Check both forearms and both upper arms in character bind space.
    // Reject full characters, weapons, and isolated hand sections.
    static bool SleeveBounds(const std::vector<unsigned char>& bytes,unsigned stride) {
        if(stride<8 || bytes.size()/stride<300)return false;
        unsigned regions[4]{};
        for(size_t i=0;i+stride<=bytes.size();i+=stride) {
            float v[3];
            if(stride==64)memcpy(v,bytes.data()+i,12);
            else {
                unsigned short h[3];memcpy(h,bytes.data()+i,6);
                for(int k=0;k<3;++k)v[k]=DirectX::PackedVector::XMConvertHalfToFloat(h[k]);
            }
            float x=std::abs(v[0]),y=v[1],z=v[2];
            if(!(x>.075f && x<.65f && y>.94f && y<1.62f && z>-.23f && z<.38f))return false;
            if(x>.38f && y<1.23f)++regions[v[0]<0];
            if(x<.34f && y>1.33f)++regions[2+(v[0]<0)];
        }
        return *std::min_element(regions,regions+4)>=12;
    }
    static unsigned ArmStride(unsigned count,unsigned start=0) {
        if(count==56640 && start==21388)return 56; // Imperial Specialist gloves
        if(count==4248 && start==19224)return 40; // First Order sleeve, legs start at 39052
        if(start)return count==17346 && start==11736 ? 52 : 0;
        // Confirmed desktop colour draws. No shader IDs or session addresses.
        switch(count) {
        case 14502:return 44; // Clone sleeves
        case 27246: case 36504:return 64; // Clone Officer gloves and sleeves
        case 9165:return 52; // Imperial Officer sleeves
        case 21387:return 56; // Imperial Specialist sleeves
        case 18168: case 11088: return 52; // First Order gloves
        case 19224: return 40; // First Order armour
        case 24816: case 10029: case 23724: return 52; // Resistance gloves and sleeves
        case 11559: return 40;
        case 11736: case 12072: case 9741: return 52;
        case 25854: return 44; // Separatist droid, combined hands and arms
        case 12312: return 64;
        case 14736: return 40;
        case 13527: case 8622: case 24204: case 10716: return 52;
        default: return 0;
        }
    }
    // Only observed blaster parts. Unknown equipment keeps its native transform.
    struct PartLayout { unsigned count,start,stride,format; };
    static constexpr PartLayout weapons[]={
        // Empire Heavy
        {1914,0,40,24},{35433,1914,40,24},
        // Empire Officer
        {13437,0,40,24},
        // Empire Specialist
        {11070,0,40,24},{30393,11070,40,24},
        // Republic Assault
        {18468,0,44,24},
        // Republic Heavy
        {23106,0,52,24},
        // Republic Officer
        {14919,0,48,24},
        // Republic Specialist
        {51315,0,40,24},
        // First Order Assault
        {42204,0,44,24},
        // First Order Heavy
        {1152,144,44,24},{37932,1296,44,24},{672,0,44,24},
        // First Order Officer
        {15999,0,44,24},
        // First Order Specialist
        {576,0,40,24},{57507,624,40,24},
        // Resistance Assault
        {16401,0,44,24},{1656,0,44,24},{4200,0,44,24},
        // Resistance Heavy
        {432,1920,44,24},{1920,0,44,24},{46443,2352,44,24},
        // Resistance Officer
        {15285,0,48,24},
        // Resistance Specialist
        {9945,37492,40,24},{16620,0,40,24},{20871,16620,40,24},
        {192,29010,40,24},{28506,0,40,24},{504,28506,40,26},{28698,29202,20,34},
        {72,46090,44,24},{46089,0,44,24},{46161,46162,20,34},
        {96,240,40,24},{41955,666,40,24},{240,0,40,24},{330,336,40,26},
        {240,84674,24,34},{42051,42622,20,34},
        {144,720,40,24},{41799,864,40,24},{720,0,40,24},{720,84608,24,34},{41943,42664,20,34},
        {34788,0,44,24},{34788,34788,20,34},{29769,0,44,24},{29769,29770,20,34},
        {144,22536,48,24},{22536,0,48,24},{22680,22680,20,34},
        {26508,0,52,24},{960,26508,52,24},{54,27468,52,24},{27522,27522,20,34},
        {24,960,40,24},{26481,984,40,24},{960,0,40,24},{960,53972,24,34},{26505,27466,20,34}
    };
    static const PartLayout* Weapon(unsigned count,unsigned start) {
        for(const auto& part:weapons)if(part.count==count && part.start==start)return &part;
        return nullptr;
    }
    // Glass and secondary barrel passes can use different render targets.
    struct Section { unsigned count,start,stride,offset,vertexBytes,indexBytes; };
    static constexpr Section attachments[]={
        // Imperial and Clone Specialist scope glass
        {96,41464,40,530600,845360,188220},{96,51316,40,729680,956240,222804},
        {240,4200,44,70620,93008,18840},{72,4440,44,73876,93008,18840},
        {96,47438,40,572440,838720,236248},
        // First Order Assault
        {144,42204,44,645964,822224,178380},
        // Heavy
        {144,0,44,0,845872,164444},{1152,144,44,1452,845872,164444},
        {1152,77304,28,818648,845872,164444},{38076,39228,20,672408,845872,164444},
        {672,0,44,0,14176,2688},{672,672,20,11616,14176,2688},
        // Specialist
        {48,576,40,8240,1045936,254752},{576,115688,24,998760,1045936,254752}
    };
    static const Section* Attachment(unsigned count,unsigned start) {
        switch(count) {
        case 240: case 72: case 96: case 144: case 1152: case 38076: case 672: case 48: case 576:
            for(const auto& a:attachments)if(count==a.count && start==a.start)return &a;
        }
        return nullptr;
    }
    static bool AttachmentSection(unsigned count,unsigned start,unsigned stride,unsigned offset,
                                  unsigned vertexBytes,unsigned indexBytes) {
        auto* a=Attachment(count,start);
        return a && a->stride==stride && a->offset==offset &&
               a->vertexBytes==vertexBytes && a->indexBytes==indexBytes;
    }
    static const InfantrySection* CapturedSection(ID3D11DeviceContext* context,unsigned count,unsigned start) {
        const auto* first=FirstSection(count,start);
        if(!first)return nullptr;
        Ptr<ID3D11Buffer> vb,ib;
        UINT stride=0,offset=0,indexOffset=0;DXGI_FORMAT format{};
        context->IAGetVertexBuffers(0,1,&vb,&stride,&offset);
        context->IAGetIndexBuffer(&ib,&format,&indexOffset);
        if(!vb || !ib || indexOffset || format!=DXGI_FORMAT_R16_UINT)return nullptr;
        Ptr<ID3D11RenderTargetView> target;
        context->OMGetRenderTargets(1,&target,nullptr);
        if(!target)return nullptr;
        D3D11_RENDER_TARGET_VIEW_DESC rt{};target->GetDesc(&rt);
        D3D11_BUFFER_DESC vertices{},indices{};
        vb->GetDesc(&vertices);ib->GetDesc(&indices);
        return MatchSection(first,stride,offset,vertices.ByteWidth,indices.ByteWidth,rt.Format);
    }
    static bool MatchesAttachment(ID3D11DeviceContext* context,unsigned count,unsigned start) {
        if(!Attachment(count,start))return false;
        Ptr<ID3D11Buffer> vb,ib;
        UINT stride=0,offset=0,indexOffset=0;DXGI_FORMAT format{};
        context->IAGetVertexBuffers(0,1,&vb,&stride,&offset);
        context->IAGetIndexBuffer(&ib,&format,&indexOffset);
        if(!vb || !ib || indexOffset || format!=DXGI_FORMAT_R16_UINT)return false;
        D3D11_BUFFER_DESC vertices{},indices{};
        vb->GetDesc(&vertices);ib->GetDesc(&indices);
        return AttachmentSection(count,start,stride,offset,vertices.ByteWidth,indices.ByteWidth);
    }
    static bool MatchesLayout(ID3D11DeviceContext* context,unsigned expected,unsigned format) {
        if(!expected)return false;
        Ptr<ID3D11Buffer> vb;UINT stride=0,offset=0;
        context->IAGetVertexBuffers(0,1,&vb,&stride,&offset);
        if(!vb || stride!=expected)return false;
        Ptr<ID3D11RenderTargetView> target;
        context->OMGetRenderTargets(1,&target,nullptr);
        if(!target)return false;
        D3D11_RENDER_TARGET_VIEW_DESC desc{};target->GetDesc(&desc);
        return static_cast<unsigned>(desc.Format)==format;
    }
    // Temporary Heavy visibility check. Only exact captured sections qualify.
    static inline std::atomic<ULONGLONG> barrelUntil{0};
    static inline std::atomic_uint barrelMask{0};
    // Heavy shroud shares count/start with another weapon's 40-byte section.
    static bool HeavyShroud(unsigned count,unsigned start,int profile) {
        return count==960 && start==0 && profile==GripProfiles::Find(37932);
    }
    static unsigned Barrel(unsigned count,unsigned start) {
        if(count==1152)return start==144?1u:start==77304?2u:0u;
        if(count==672)return start==0?4u:start==672?8u:0u;
        return 0;
    }
    static inline std::atomic_uint barrelSeen{0},barrelApplied{0};
    static inline std::atomic<ULONGLONG> specialistUntil{0};
    static inline std::atomic_bool testGlass{false};
    static inline std::atomic_uint testMatches{0};
    static bool SpecialistSection(bool glass,unsigned count,unsigned start) {
        return glass ? count==96 && start==47438 : count==13524 && start==0;
    }
    static bool SpecialistCheck(ID3D11DeviceContext* context,unsigned count,unsigned start) {
        const auto end=specialistUntil.load();
        if(!end || GripProfiles::active!=GripProfiles::Find(16620))return false;
        const bool glass=testGlass.load();
        if(!SpecialistSection(glass,count,start) || GetTickCount64()>=end)return false;
        if(glass ? !MatchesAttachment(context,count,start) :
            !MatchesLayout(context,40,DXGI_FORMAT_R10G10B10A2_UNORM))return false;
        ++testMatches;
        return true;
    }
    static inline bool tracking=false;
    bool controllerOrientation=false,stowed=false;
    void SetMotion(const Matrix4& value,bool preserveOrigin=false,float focal=0,bool direct=false) {
        controllerOrientation=direct;
        motion=value;
        motion.o.w=-focal;
        motion.y.w=preserveOrigin?1.f:0.f;
        dirty=true;
    }
    // Controller poses are sampled once in eye zero. Only the eye baseline
    // needs conversion from XR metres to game units.
    static Matrix4 OtherEye(const Matrix4& left,const Matrix4& right,float units) {
        auto change=ComposeRigid(InverseRigid(right),left);
        change.o.x*=units; change.o.y*=units; change.o.z*=units;
        return change;
    }
    void BeginRightEye(const Matrix4& change) {
        const float focal=-motion.o.w;
        const bool preserve=motion.y.w!=0;
        SetMotion(ComposeRigid(change,motion),preserve,focal,controllerOrientation);
        draws=armDraws=extraDraws=inspected=0;
    }
    int observed=-1;
    void Observe(unsigned count) {
        const int i=GripProfiles::Find(count);
        if(i>=0)observed=i;
    }
    void NextFrame(){
        armCount=0;
        GripProfiles::active=observed;
        observed=-1;draws=armDraws=extraDraws=inspected=0;
    }
    HRESULT Initialize(ID3D11Device* device,ID3D11DeviceContext* immediate) {
        Ptr<ID3D11Device1> dev;
        HRESULT hr=device->QueryInterface(IID_PPV_ARGS(&dev));if(FAILED(hr))return hr;
        hr=immediate->QueryInterface(IID_PPV_ARGS(&ctx));if(FAILED(hr))return hr;
        const auto level=device->GetFeatureLevel();D3D_FEATURE_LEVEL chosen{};
        hr=dev->CreateDeviceContextState(0,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device),&chosen,&state);
        if(FAILED(hr))return hr;
        const char code[]=R"(
cbuffer Camera:register(b0){float4 v[80];};
cbuffer Motion:register(b1){float4 dx,dy,dz,dt;};
Buffer<float4> instanceData:register(t0);
StructuredBuffer<float4> bones:register(t1);
Buffer<float4> glove:register(t2);
groupshared float3 sums[80];
RWStructuredBuffer<float4> result:register(u0);
[numthreads(80,1,1)]
void CS(uint i:SV_GroupIndex) {
    float4 row=v[i];
    // Local camera and world camera share rotation. The local pass has
    // rebased coordinates, no jitter, and a separate depth translation.
    bool localView=all(abs(v[37].xyz)<4.0) && v[6].z==0 && v[7].z==0 &&
        v[6].x>0 && v[7].y>0 && v[9].z==-1 && abs(v[13].w+v[4].w)>0.001 &&
        abs(dot(v[2].xyz,v[37].xyz)+v[2].w)<0.01;
    // The native VS has already applied skinning and the first-person projection.
    // Undo perspective using clip W before averaging, so near fingers do not dominate.
    float3 palm=0;
    if(dz.w==5) {
        float3 sum=0;
        for(uint k=i;k<(uint)dy.w;k+=80) {
            float4 clip=glove[k];
            sum+=float3(clip.x/v[6].x,clip.y/v[7].y,-clip.w);
        }
        sums[i]=sum;
        GroupMemoryBarrierWithGroupSync();
        [loop] for(uint t=0;t<80;t++) palm+=sums[t];
        palm/=dy.w;
        if(!all(isfinite(palm)) || any(abs(palm)>3) || palm.z>=-.01) {result[i]=row;return;}
    }
    if(localView && dx.w==2) {
        // Native pose after a square resize. Keep the game vertical FOV (including
        // ADS), depth and animation. Correct only the cached horizontal aspect.
        // Shift the local view before projection, leaving world geometry alone.
        if(i==2)row.w+=dt.x;
        if(i==10 || i==14)row.w+=v[6].x*dt.x;
        if(i==6 || i==10 || i==14)row*=v[7].y/v[6].x;
        // Scale both first-person clip axes about the optical centre.
        if(i==6 || i==7 || i==10 || i==11 || i==14 || i==15)row*=dt.y;
        // Approximate unzoomed grip centre in normalised clip coordinates.
        // Add a multiple of clip W so the pivot stays fixed across depth.
        if(dt.z!=0) {
            if(i==6 || i==10 || i==14)row+=v[i+3]*(.45*dt.z);
            if(i==7 || i==11 || i==15)row-=v[i+2]*(.48*dt.z);
        }
    } else if(localView && dx.w==1) {
        // Collapse clip-space X only in the private first-person draw.
        if(i==6 || i==10 || i==14)row=0;
    } else if(localView) {
        float3x3 rot=transpose(float3x3(dx.xyz,dy.xyz,dz.xyz));
        float3x3 nativeView=float3x3(v[2].xyz,v[3].xyz,v[4].xyz);
        float3x3 moved=mul(rot,nativeView);
        float3 translationDelta=dt.xyz;
        if(dz.w>=7 && dz.w<=11) {
            // The plate and glove must rotate about exactly the same posed
            // point. Averaging each part separately would centre the plate.
            uint n,stride; bones.GetDimensions(n,stride);
            uint base=asuint(instanceData[12].x);
            uint offset=dz.w==10 ? 99u : dz.w==11 ? 144u : dz.w==8 ? 249u : 111u;
            if(n<offset+3 || base>n-offset-3){result[i]=row;return;}
            uint j=base+offset;
            float4 anchor=dz.w>=10 ? float4(dz.w==10?.736:-.736,1.413,-.078,1) : float4(dz.w==8 ? -.505 : .505,1.053,.283,1);
            float3 wrist=float3(dot(bones[j],anchor),dot(bones[j+1],anchor),dot(bones[j+2],anchor));
            float3 local=mul(nativeView,wrist)+float3(v[2].w,v[3].w,v[4].w);
            if(!all(isfinite(local)) || any(abs(local)>2)){result[i]=row;return;}
            if(dz.w>=9) {
                // Cancel the parked off-hand orientation before applying controller rotation.
                float3x3 wristView=mul(nativeView,float3x3(bones[j].xyz,bones[j+1].xyz,bones[j+2].xyz));
                float3x3 rest=float3x3(.841,-.432,-.327,-.454,-.891,.009,-.295,.141,-.945);
                if(dz.w==10)rest=float3x3(.779693,-.014758,-.625987,.257094,-.904022,.341534,-.570947,-.427230,-.701066);
                if(dz.w==11)rest=float3x3(-.063192,.984552,-.163288,.057397,.166929,.984296,.996350,.052827,-.067058);
                rot=mul(rot,mul(rest,transpose(wristView)));
                moved=mul(rot,nativeView);
            }
            translationDelta-=mul(rot,local);
        } else if(dz.w==5) {
            translationDelta-=mul(rot,palm);
        } else if(dz.w!=0) {
            // Default infantry blasters share the bone 6 grip frame.
            uint n,stride; bones.GetDimensions(n,stride);
            uint base=asuint(instanceData[12].x);
            // Imperial glove joint 110 follows the weapon root. Transform
            // the original support animation exactly as the weapon mesh.
            uint offset=dz.w==12 ? 180u : dz.w==6 ? 330u : 18u;
            if(n<offset+3 || base>n-(offset+3)){result[i]=row;return;}
            uint j=base+offset;
            // Joint 60 shares the weapon rotation but has a different origin.
            float4 anchor=dz.w==12 ? float4(-.00042,-.03829,.02727,1) : float4(0,-.035,-.030,1);
            float3 grip=float3(dot(bones[j],anchor),dot(bones[j+1],anchor),dot(bones[j+2],anchor));
            float3 local=mul(nativeView,grip)+float3(v[2].w,v[3].w,v[4].w);
            if(!all(isfinite(local)) || any(abs(local)>1.5)){result[i]=row;return;}
            if(dz.w>=2) {
                // Bone 6 points along model +Z. OpenXR aim points along -Z.
                // Cancel native view and bone rotation before applying eye-relative aim.
                float3x3 bone=float3x3(bones[j].xyz,bones[j+1].xyz,bones[j+2].xyz);
                float3x3 basis=mul(nativeView,bone);
                // Invert the measured uniform scale as well as the rotation.
                // Keep discovery of unknown draws restricted to rigid models.
                float scale2=dot(basis[0],basis[0]);
                if((dz.w==2 || dz.w==6 || dz.w==12) && scale2>=.49 && scale2<=1.69) {
                    float3x3 unit=basis*rsqrt(scale2);
                    if(abs(determinant(unit)-1)<.002 &&
                       abs(dot(unit[1],unit[1])-1)<.002 && abs(dot(unit[2],unit[2])-1)<.002 &&
                       abs(dot(unit[0],unit[1]))<.002 && abs(dot(unit[0],unit[2]))<.002 &&
                       abs(dot(unit[1],unit[2]))<.002) basis/=scale2;
                    else {result[i]=row;return;}
                } else if(!(abs(determinant(basis)-1)<.05)){result[i]=row;return;}
                // Unknown sections must have a weapon grip in the native view.
                // Test before applying controller rotation or the square projection.
                if(dz.w==3) {
                    float3 origin=mul(nativeView,float3(bones[j].w,bones[j+1].w,bones[j+2].w))
                                 +float3(v[2].w,v[3].w,v[4].w);
                    float3 alignment=float3(-basis[0][0],basis[1][1],-basis[2][2]);
                    if(!all(abs(origin-float3(.12,-.15,-.20))<.55) || !all(alignment>.60)) {
                        result[i]=row;return;
                    }
                }
                if(dx.w==3) {
                    if(i==6 || i==10 || i==14)row=0;
                    result[i]=row;return;
                }
                float3x3 modelToAim=float3x3(-1,0,0,0,1,0,0,0,-1);
                rot=mul(mul(rot,modelToAim),transpose(basis));
                moved=mul(rot,nativeView);
            }
            if(dz.w==4) {
                // Desktop comparison keeps the native pose, shifting accepted parts only.
                rot=float3x3(1,0,0,0,1,0,0,0,1);
                moved=nativeView;
            } else translationDelta-=mul(rot,local);
        }
        float3 shift=mul(rot,float3(v[2].w,v[3].w,v[4].w))+translationDelta;
        if(i>=2 && i<=4)row=float4(moved[i-2],shift[i-2]);
        if(i>=10 && i<18) {
            // Preserve the game's separate depth origin. Apply the change
            // to both absolute and camera-relative projection matrices.
            float3 p=v[6+(i-10)%4].xyz;
            row.xyz+=mul(p,moved-nativeView);
            // Rows 14-17 already take camera-relative vertices. Rotating
            // the view origin here again makes pitch translate the weapon.
            float3 translation=i<14 ? shift-float3(v[2].w,v[3].w,v[4].w) : translationDelta;
            row.w+=dot(p,translation);
        }
        // Camera-relative shaders may already subtract this origin before projection.
        if(i==37 && dy.w==0)row.xyz-=mul(translationDelta,moved);
        // Square VR view. Rescale both clip axes, including their translations,
        // while retaining the native near plane and depth convention.
        if(dt.w<0) {
            if(i==6 || i==10 || i==14)row*=(-dt.w/v[6].x);
            if(i==7 || i==11 || i==15)row*=(-dt.w/v[7].y);
        }
    }
    result[i]=row;
})";
        Ptr<ID3DBlob> blob;
        hr=D3DCompile(code,sizeof(code)-1,nullptr,nullptr,nullptr,"CS","cs_5_0",0,0,&blob,nullptr);
        if(FAILED(hr))return hr;
        hr=device->CreateComputeShader(blob->GetBufferPointer(),blob->GetBufferSize(),nullptr,&shader);
        if(FAILED(hr))return hr;
        D3D11_BUFFER_DESC b{};b.ByteWidth=1280;b.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
        b.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;b.StructureByteStride=16;
        hr=device->CreateBuffer(&b,nullptr,&output);if(FAILED(hr))return hr;
        hr=device->CreateUnorderedAccessView(output.Get(),nullptr,&view);if(FAILED(hr))return hr;
        b={};b.ByteWidth=1280;b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        static_assert(sizeof(Matrix4)==64);
        b.ByteWidth=sizeof(Matrix4);
        hr=device->CreateBuffer(&b,nullptr,&params);if(FAILED(hr))return hr;
        b.ByteWidth=1280;
        return device->CreateBuffer(&b,nullptr,&constant);
    }
    // Keep discovery bounded and independent of the established meshes' draw budget.
    static bool CandidateLayout(unsigned stride,unsigned format) {
        return stride>=40 && stride<=64 && !(stride%4) &&
            (format==DXGI_FORMAT_R10G10B10A2_UNORM || format==DXGI_FORMAT_R11G11B10_FLOAT);
    }
    template<class Draw> bool TryExtra(Draw&& draw,bool desktop=false) {
        if((!desktop && !controllerOrientation) || !constant || extraDraws>=16 || inspected>=48)return false;
        Ptr<ID3D11Buffer> vb;UINT stride=0,offset=0;
        ctx->IAGetVertexBuffers(0,1,&vb,&stride,&offset);
        if(!vb || !CandidateLayout(stride,DXGI_FORMAT_R10G10B10A2_UNORM))return false;
        Ptr<ID3D11RenderTargetView> target;ctx->OMGetRenderTargets(1,&target,nullptr);
        if(!target)return false;
        D3D11_RENDER_TARGET_VIEW_DESC rt{};target->GetDesc(&rt);
        if(!CandidateLayout(stride,rt.Format))return false;
        ++inspected;
        return Submit(draw,false,true,0,true,desktop);
    }
    static Matrix4 RightMotion(const Matrix4& eye,const Matrix4& grip,float scale) {
        // Mirror left calibration and cancel the difference between the two
        // native E-11 wrist orientations in the measured idle pose.
        const Matrix4 wrist{{-.080f,-.932f,-.353f,0},{.813f,.144f,-.564f,0},
                            {.576f,-.332f,.747f,0},{0,0,0,1}};
        auto trim=RightGloveTrim::Transform(false);
        auto delta=ComposeRigid(InverseRigid(eye),ComposeRigid(grip,ComposeRigid(trim,wrist)));
        delta.o.x*=scale;delta.o.y*=scale;delta.o.z*=scale;
        return delta;
    }
    static Matrix4 LeftMotion(const Matrix4& eye,const Matrix4& grip,float scale) {
        auto delta=ComposeRigid(InverseRigid(eye),LeftGloveTrim::Apply(grip));
        delta.o.x*=scale;delta.o.y*=scale;delta.o.z*=scale;
        return delta;
    }
    // One stream buffer for all known infantry draws. Only average the current range.
    bool InitPalm() {
        if(palmView)return true;
        Ptr<ID3D11Device> device;ctx->GetDevice(&device);
        const char gs[]=R"(
struct Vertex {float4 p:SV_Position;};
[maxvertexcount(3)]
void GS(triangle Vertex input[3],inout PointStream<Vertex> outputStream) {
    [unroll] for(uint k=0;k<3;k++) outputStream.Append(input[k]);
})";
        Ptr<ID3DBlob> code;
        if(FAILED(D3DCompile(gs,sizeof(gs)-1,nullptr,nullptr,nullptr,"GS","gs_5_0",0,0,&code,nullptr)))return false;
        D3D11_SO_DECLARATION_ENTRY position{0,"SV_Position",0,0,4,0};
        UINT stride=16;
        if(FAILED(device->CreateGeometryShaderWithStreamOutput(code->GetBufferPointer(),code->GetBufferSize(),
            &position,1,&stride,1,D3D11_SO_NO_RASTERIZED_STREAM,nullptr,palmCapture.ReleaseAndGetAddressOf())))return false;
        D3D11_BUFFER_DESC desc{};desc.ByteWidth=65536*16;
        desc.BindFlags=D3D11_BIND_STREAM_OUTPUT|D3D11_BIND_SHADER_RESOURCE;
        if(FAILED(device->CreateBuffer(&desc,nullptr,palmBuffer.ReleaseAndGetAddressOf())))return false;
        D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
        viewDesc.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;viewDesc.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
        viewDesc.Buffer.NumElements=65536;
        return SUCCEEDED(device->CreateShaderResourceView(palmBuffer.Get(),&viewDesc,&palmView));
    }
    template<class Draw> void TrackPalm(Draw&& draw,const Matrix4& delta,float focal,unsigned vertices) {
        if(!vertices || vertices>65536 || vertices%3){draw();return;}
        D3D11_PRIMITIVE_TOPOLOGY topology{};ctx->IAGetPrimitiveTopology(&topology);
        Ptr<ID3D11GeometryShader> gs;ctx->GSGetShader(&gs,nullptr,nullptr);
        ID3D11Buffer* streams[4]{};ctx->SOGetTargets(4,streams);
        bool busy=false;
        for(auto stream:streams)if(stream){busy=true;stream->Release();}
        if(gs || busy || topology!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST || !InitPalm()){draw();return;}
        UINT offset=0;auto* buffer=palmBuffer.Get();
        ctx->GSSetShader(palmCapture.Get(),nullptr,0);
        ctx->SOSetTargets(1,&buffer,&offset);
        draw();
        ctx->SOSetTargets(0,nullptr,nullptr);
        ctx->GSSetShader(nullptr,nullptr,0);
        const auto saved=motion;
        motion=delta;motion.o.w=-focal;motion.y.w=static_cast<float>(vertices);
        dirty=true;
        if(!Submit(draw,false,false,0,false,false,false,true,true))draw();
        motion=saved;dirty=true;
    }
    template<class Draw> void TrackWrist(Draw&& draw,const Matrix4& delta,float focal,bool right,bool officer=false,bool droid=false) {
        const auto saved=motion;
        motion=delta;motion.o.w=-focal;motion.y.w=1;dirty=true;
        if(!Submit(draw,false,true,0,false,false,false,true,false,false,droid?(right?11u:10u):right?8u:officer?9u:7u))draw();
        motion=saved;dirty=true;
    }
    template<class Draw> void PreviewLeft(Draw&& draw,float x,float y) {
        const auto saved=motion;
        motion={{1,0,0,0},{0,1,0,0},{0,0,1,0},{x,y,0,0}};
        dirty=true;
        if(!Submit(draw,false,false,0,false,false,false,true))draw();
        motion=saved;
        dirty=true;
    }
    template<class Draw> void SupportHand(Draw&& draw,bool droid=false) {
        if(!Submit(draw,false,true,0,false,false,false,true,false,true,droid?12u:0u))draw();
    }
    template<class Draw> void EquippedHand(Draw&& draw,bool droid=false) {
        if(droid){SupportHand(draw,true);return;}
        // Adjust only the glove in weapon space. Restore the original constants
        // before any following weapon, attachment or support draw.
        const auto saved=motion;
        motion=ComposeRigid(saved,RightGloveTrim::Transform(true));
        motion.o.w=saved.o.w;motion.y.w=saved.y.w;
        dirty=true;
        SupportHand(draw);
        motion=saved;dirty=true;
    }
    template<class Draw> void NativeSquare(Draw&& draw,bool arm=false) {
        if(!Submit(draw,false,false,0,false,false,true,arm))draw();
    }
    template<class Draw> void Run(Draw&& draw,bool hide=false,bool model=false,unsigned barrel=0) {
        if(!Submit(draw,hide,model,barrel,false))draw();
    }
private:
    template<class Draw> bool Submit(Draw&& draw,bool hide,bool model,unsigned barrel,bool extra,bool desktop=false,
                                     bool square=false,bool arm=false,bool palm=false,bool support=false,unsigned wrist=0) {
        auto& used=(hide || arm)?armDraws:draws;
        if(!constant || (!extra && used>=16))return false;
        Ptr<ID3D11Buffer> source;UINT first=0,count=0;
        ctx->VSGetConstantBuffers1(2,1,&source,&first,&count);
        if(!source || count!=80)return false;
        D3D11_BUFFER_DESC desc{};source->GetDesc(&desc);
        if(extra && (first || desc.ByteWidth!=2048))return false;
        if(first>desc.ByteWidth/16 || desc.ByteWidth/16-first<80)return false;
        Ptr<ID3D11ShaderResourceView> instance,palette;
        if(model) {
            ctx->VSGetShaderResources(0,1,&instance);ctx->VSGetShaderResources(2,1,&palette);
            if(!instance || !palette)return false;
            D3D11_SHADER_RESOURCE_VIEW_DESC a{},b{};instance->GetDesc(&a);palette->GetDesc(&b);
            if(extra && a.Buffer.NumElements!=16)return false;
            if(a.ViewDimension!=D3D11_SRV_DIMENSION_BUFFER || a.Format!=DXGI_FORMAT_R32G32B32A32_FLOAT ||
               a.Buffer.NumElements<13 || b.ViewDimension!=D3D11_SRV_DIMENSION_BUFFER ||
               b.Format!=DXGI_FORMAT_UNKNOWN)return false;
        }
        if(barrel)barrelApplied.fetch_or(barrel);
        if(extra)++extraDraws;else ++used;
        Ptr<ID3DDeviceContextState> prev;
        ctx->SwapDeviceContextState(state.Get(),&prev);
        auto* cb=source.Get();auto* uav=view.Get();
        if(square || dirty || hide!=wasHidden || model || motion.z.w!=0) {
            auto data=motion;
            motion.z.w=data.z.w=wrist?float(wrist):support?6.f:palm?5.f:desktop?4.f:extra?3.f:model?(controllerOrientation?2.f:1.f):0.f;
            if(square) {
                data.o.x=0;data.o.y=1.f;data.o.z=0;
                const float trim=PairCapture::weaponTrim.load();
                const unsigned slot=PairCapture::weaponSlot;
                if(trim>0 && slot<2) {
                    // Keep 50% of world disparity after scaling: s*(1-2*shift/IPD)=0.5.
                    const float scale=PairCapture::preview ? (arm?PairCapture::armPercent/100.f:.80f) : 1.f;
                    if(arm) {
                        ++PairCapture::armCalls[slot];
                        if(PairCapture::preview)data.o.z=1.f-scale/.80f;
                    }
                    data.o.y=scale;
                    data.o.x=(slot?trim:-trim)*(2.f-1.f/scale);
                    ++PairCapture::weaponCalls[slot];
                }
            }
            data.x.w=square?2.f:hide?1.f:stowed && model && !arm?(extra?3.f:1.f):0.f;
            ctx->UpdateSubresource(params.Get(),0,nullptr,&data,0,0);
            dirty=square;wasHidden=hide;
        }
        auto* transform=params.Get();ctx->CSSetConstantBuffers(1,1,&transform);
        ctx->CSSetShader(shader.Get(),nullptr,0);
        ctx->CSSetConstantBuffers1(0,1,&cb,&first,&count);
        ctx->CSSetUnorderedAccessViews(0,1,&uav,nullptr);
        ID3D11ShaderResourceView* inputs[]={instance.Get(),palette.Get()};
        if(model)ctx->CSSetShaderResources(0,2,inputs);
        auto* glove=palmView.Get();
        if(palm)ctx->CSSetShaderResources(2,1,&glove);
        ctx->Dispatch(1,1,1);
        if(palm){glove=nullptr;ctx->CSSetShaderResources(2,1,&glove);}
        if(model){inputs[0]=inputs[1]=nullptr;ctx->CSSetShaderResources(0,2,inputs);}
        uav=nullptr;ctx->CSSetUnorderedAccessViews(0,1,&uav,nullptr);
        ID3D11Buffer* none=nullptr;ctx->CSSetConstantBuffers(0,1,&none);
        ctx->CopyResource(constant.Get(),output.Get());
        ctx->SwapDeviceContextState(prev.Get(),nullptr);
        auto* temp=constant.Get();UINT zero=0;
        ctx->VSSetConstantBuffers1(2,1,&temp,&zero,&count);
        draw();
        ctx->VSSetConstantBuffers1(2,1,&cb,&first,&count);
        return true;
    }
};
}
