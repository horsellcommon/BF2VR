#pragma once
#ifdef BF2VR_DIAGNOSTICS
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <atomic>
#include <array>
#include <mutex>
#include <istream>
#include <CameraAnchor.h>
#include <DirectXMath.h>

namespace BF2VR {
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

// Calibrate the grip relative to the centre of the head, then express the
// same rigid motion about each eye so rotation does not change stereo spacing.
struct WeaponMotion {
    Matrix4 reference{},filtered{};
    XrTime lastTime=0;
    bool calibrated=false;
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
    static Matrix4 Smooth(const Matrix4& previous,const Matrix4& next,float dt) {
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
        const float tau=.018f+.045f/(1.f+angle*5.f);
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
            // Filter physical motion in tracking space so head turns have no filter lag.
            const auto sample=(pairMode&Absolute)?grip:local;
            if((pairMode&Raw) || !time || !lastTime || time<lastTime || time-lastTime>150000000)
                filtered=sample;
            else {
                const float dt=float(time-lastTime)*1e-9f;
                const auto prev=filtered.o;
                filtered=Smooth(filtered,sample,dt);
                if(pairMode&Absolute) {
                    const float x=sample.o.x-prev.x,y=sample.o.y-prev.y,z=sample.o.z-prev.z;
                    const float distance=std::sqrt(x*x+y*y+z*z);
                    const float tau=.008f+.045f/(1.f+distance*distance*2500.f);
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
                    Matrix4 trim{{1,0,0,0},{0,1,0,0},{0,0,1,0},pivot};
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
    Ptr<ID3D11Buffer> output,constant,params;
    Matrix4 motion{{1,0,0,0},{0,1,0,0},{0,0,1,0},{-.06f,0,0,1}};
    bool dirty=true,wasHidden=false;
    Ptr<ID3D11UnorderedAccessView> view;
    unsigned draws=0;
public:
    static inline std::atomic<ULONGLONG> until{0};
    static inline std::atomic_bool requested=false,hideArms=false;
    static unsigned ArmStride(unsigned count,unsigned start=0) {
        if(start)return count==17346 && start==11736 ? 52 : 0;
        // Confirmed desktop colour draws. No shader IDs or session addresses.
        switch(count) {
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
    static inline bool tracking=false;
    bool controllerOrientation=false;
    void SetMotion(const Matrix4& value,bool preserveOrigin=false,float focal=0,bool direct=false) {
        controllerOrientation=direct;
        motion=value;
        motion.o.w=-focal;
        motion.y.w=preserveOrigin?1.f:0.f;
        dirty=true;
    }
    void NextFrame(){draws=0;}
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
RWStructuredBuffer<float4> result:register(u0);
[numthreads(80,1,1)]
void CS(uint i:SV_GroupIndex) {
    float4 row=v[i];
    // Local camera and world camera share rotation. The local pass has
    // rebased coordinates, no jitter, and a separate depth translation.
    bool localView=all(abs(v[37].xyz)<4.0) && v[6].z==0 && v[7].z==0 &&
        v[6].x>0 && v[7].y>0 && v[9].z==-1 && abs(v[13].w+v[4].w)>0.001 &&
        abs(dot(v[2].xyz,v[37].xyz)+v[2].w)<0.01;
    if(localView && dx.w!=0) {
        // Collapse clip-space X only in the private first-person draw.
        if(i==6 || i==10 || i==14)row=0;
    } else if(localView) {
        float3x3 rot=transpose(float3x3(dx.xyz,dy.xyz,dz.xyz));
        float3x3 nativeView=float3x3(v[2].xyz,v[3].xyz,v[4].xyz);
        float3x3 moved=mul(rot,nativeView);
        float3 translationDelta=dt.xyz;
        if(dz.w!=0) {
            // This blaster's handle vertices are rigidly weighted to bone 6.
            uint n,stride; bones.GetDimensions(n,stride);
            uint base=asuint(instanceData[12].x);
            if(n<21 || base>n-21){result[i]=row;return;}
            uint j=base+18;
            float4 anchor=float4(0,-.035,-.030,1);
            float3 grip=float3(dot(bones[j],anchor),dot(bones[j+1],anchor),dot(bones[j+2],anchor));
            float3 local=mul(nativeView,grip)+float3(v[2].w,v[3].w,v[4].w);
            if(!all(isfinite(local)) || any(abs(local)>1.5)){result[i]=row;return;}
            if(dz.w==2) {
                // Bone 6 points along model +Z. OpenXR aim points along -Z.
                // Cancel native view and bone rotation before applying eye-relative aim.
                float3x3 bone=float3x3(bones[j].xyz,bones[j+1].xyz,bones[j+2].xyz);
                float3x3 basis=mul(nativeView,bone);
                if(!(abs(determinant(basis)-1)<.05)){result[i]=row;return;}
                float3x3 modelToAim=float3x3(-1,0,0,0,1,0,0,0,-1);
                rot=mul(mul(rot,modelToAim),transpose(basis));
                moved=mul(rot,nativeView);
            }
            translationDelta-=mul(rot,local);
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
    template<class Draw> void Run(Draw&& draw,bool hide=false,bool model=false) {
        if(!constant || draws>=16){draw();return;}
        Ptr<ID3D11Buffer> source;UINT first=0,count=0;
        ctx->VSGetConstantBuffers1(2,1,&source,&first,&count);
        if(!source || count!=80){draw();return;}
        D3D11_BUFFER_DESC desc{};source->GetDesc(&desc);
        if(first>desc.ByteWidth/16 || desc.ByteWidth/16-first<80){draw();return;}
        Ptr<ID3D11ShaderResourceView> instance,palette;
        if(model) {
            ctx->VSGetShaderResources(0,1,&instance);ctx->VSGetShaderResources(2,1,&palette);
            if(!instance || !palette){draw();return;}
            D3D11_SHADER_RESOURCE_VIEW_DESC a{},b{};instance->GetDesc(&a);palette->GetDesc(&b);
            if(a.ViewDimension!=D3D11_SRV_DIMENSION_BUFFER || a.Format!=DXGI_FORMAT_R32G32B32A32_FLOAT ||
               a.Buffer.NumElements<13 || b.ViewDimension!=D3D11_SRV_DIMENSION_BUFFER ||
               b.Format!=DXGI_FORMAT_UNKNOWN){draw();return;}
        }
        ++draws;
        Ptr<ID3DDeviceContextState> prev;
        ctx->SwapDeviceContextState(state.Get(),&prev);
        auto* cb=source.Get();auto* uav=view.Get();
        if(dirty || hide!=wasHidden || model || motion.z.w!=0) {
            auto data=motion;
            motion.z.w=data.z.w=model?(controllerOrientation?2.f:1.f):0.f;
            data.x.w=hide?1.f:0.f;
            ctx->UpdateSubresource(params.Get(),0,nullptr,&data,0,0);
            dirty=false;wasHidden=hide;
        }
        auto* transform=params.Get();ctx->CSSetConstantBuffers(1,1,&transform);
        ctx->CSSetShader(shader.Get(),nullptr,0);
        ctx->CSSetConstantBuffers1(0,1,&cb,&first,&count);
        ctx->CSSetUnorderedAccessViews(0,1,&uav,nullptr);
        ID3D11ShaderResourceView* inputs[]={instance.Get(),palette.Get()};
        if(model)ctx->CSSetShaderResources(0,2,inputs);
        ctx->Dispatch(1,1,1);
        if(model){inputs[0]=inputs[1]=nullptr;ctx->CSSetShaderResources(0,2,inputs);}
        uav=nullptr;ctx->CSSetUnorderedAccessViews(0,1,&uav,nullptr);
        ID3D11Buffer* none=nullptr;ctx->CSSetConstantBuffers(0,1,&none);
        ctx->CopyResource(constant.Get(),output.Get());
        ctx->SwapDeviceContextState(prev.Get(),nullptr);
        auto* temp=constant.Get();UINT zero=0;
        ctx->VSSetConstantBuffers1(2,1,&temp,&zero,&count);
        draw();
        ctx->VSSetConstantBuffers1(2,1,&cb,&first,&count);
    }
};
}
#endif
