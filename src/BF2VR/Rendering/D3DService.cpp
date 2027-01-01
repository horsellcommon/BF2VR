#include <ViewTrace.h>
#include <PairCapture.h>
#include <LightingCapture.h>
#include <thread>
#include <SceneComposite.h>
#include <RendererHost.h>
#include <chrono>
#include <QuestGamepad.h>
#include <WeaponInput.h>
#include <SquareSource.h>
#include <VrOptions.h>
#include <ActionsService.h>
// Copyright Ethan Porcaro

// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.

#include <D3DService.h>
#include <Logging.h>
#include <OpenXRService.h>
#include <Runtime.h>
#include <BF2Service.h>
#include <Classes.h>
#include <wrl/client.h>
#include <format>
#include <DxgiProbe.h>
#include <Timing.h>
#ifdef BF2VR_DIAGNOSTICS
#include <EyeReadback.h>
#include <EyeStripTrace.h>
#include <RotationTrace.h>
#endif
#include <fstream>
#include <DrawAudit.h>
#include <HudTransform.h>
#include <algorithm>
#include <HudMenuGuard.h>
#include <MenuInput.h>
#include <MenuShader.h>
#include <HudStartup.h>
#ifdef BF2VR_DIAGNOSTICS
#include <MarkerCameraAudit.h>
#include "FlashTrace.h"
#endif
#include <MarkerGeometryAudit.h>
#include <WeaponProbe.h>
#include <DirectXPackedVector.h>
#include <WeaponRay.h>

#include "FlashAnchor.h"

#include <UiAnchorTransform.h>
namespace BF2VR {
namespace {
SafetyHookInline clearTrialHook,bindTrialHook,resolveDispatchHook;
void STDMETHODCALLTYPE ResolveDispatch(ID3D11DeviceContext* ctx,UINT x,UINT y,UINT z) {
    auto& pair=LightingCapture::pair;
    if(x==270 && y>1 && Runtime::enabled && ctx==D3DService::pContext &&
       PairCapture::preview && pair.count==1 && !pair.sealed && !pair.resolved) {
        using Microsoft::WRL::ComPtr;
        ComPtr<ID3D11ShaderResourceView> source;
        ctx->CSGetShaderResources(3,1,&source);
        ComPtr<ID3D11Resource> from;
        if(source)source->GetResource(&from);
        ComPtr<ID3D11Texture2D> input;
        if(from && SUCCEEDED(from.As(&input)) && reinterpret_cast<uintptr_t>(input.Get())==pair.first) {
            ID3D11UnorderedAccessView* views[8]{};
            ctx->CSGetUnorderedAccessViews(0,8,views);
            uintptr_t target=0;
            unsigned matches=0,slot=0;
            for(unsigned k=0;k<8;++k) {
                if(!views[k])continue;
                ComPtr<ID3D11UnorderedAccessView> view;
                view.Attach(views[k]);
                ComPtr<ID3D11Resource> to;
                view->GetResource(&to);
                ComPtr<ID3D11Texture2D> output;
                if(FAILED(to.As(&output)) || input.Get()==output.Get())continue;
                D3D11_TEXTURE2D_DESC d{};output->GetDesc(&d);
                D3D11_UNORDERED_ACCESS_VIEW_DESC u{};view->GetDesc(&u);
                if(d.Width==2160 && d.Height==2160 && d.Format==DXGI_FORMAT_R11G11B10_FLOAT &&
                   d.ArraySize==1 && u.ViewDimension==D3D11_UAV_DIMENSION_TEXTURE2D && !u.Texture2D.MipSlice) {
                    target=reinterpret_cast<uintptr_t>(output.Get());slot=k;++matches;
                }
            }
            if(matches==1)pair.resolved=target;
            static unsigned reports=0;
            if(reports<4){++reports;Logging::Log(std::format("[PairAA] dispatch={}x{}x{} matches={} slot={}",x,y,z,matches,slot));}
        }
    }
    resolveDispatchHook.unsafe_call<void>(ctx,x,y,z);
}
void STDMETHODCALLTYPE BindTrial(ID3D11DeviceContext* ctx,UINT n,ID3D11RenderTargetView* const* next,ID3D11DepthStencilView* depth) {
    if(ctx==D3DService::pContext && Runtime::enabled && LightingCapture::enabled &&
       LightingCapture::pair.count==1 && !LightingCapture::pair.sealed) {
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> current;
        ctx->OMGetRenderTargets(1,&current,nullptr);
        if(current && (!n || !next || current.Get()!=next[0]))
            LightingCapture::pair.Boundary(ctx,false,PairCapture::trace.frame,PairCapture::trace.age,current.Get(),true);
    }
    bindTrialHook.unsafe_call<void>(ctx,n,next,depth);
}
void STDMETHODCALLTYPE ClearTrial(ID3D11DeviceContext* ctx,ID3D11RenderTargetView* target,const FLOAT color[4]) {
    if(ctx==D3DService::pContext && Runtime::enabled && LightingCapture::enabled && target &&
        LightingCapture::pair.count==1 && !LightingCapture::pair.sealed) {
        LightingCapture::pair.Boundary(ctx,false,PairCapture::trace.frame,PairCapture::trace.age,target);
    }
    clearTrialHook.unsafe_call<void>(ctx,target,color);
}
SafetyHookInline deferredDrawHook,deferredIndexedHook,deferredIndexedInstancedHook,deferredInstancedHook,deferredResourcesHook;
void RecordDraw(ID3D11DeviceContext*,unsigned,unsigned,unsigned);
void TrackHudResources(ID3D11DeviceContext*,UINT,UINT,ID3D11ShaderResourceView* const*);
#ifdef BF2VR_DIAGNOSTICS
std::filesystem::path captureDirectory;
bool capturePending=false;
EyeStripTrace eyeTrace,sourceTrace,rotatedTrace;
RotationTrace rotation;
#endif
WeaponProbe weaponProbe;
FlashAnchor flashAnchor;
bool flashAnchorReady=false;
// Sample indexed weapon sections once per layout. Never wait for a GPU readback.
struct BarrelSurvey {
    using Buffer=Microsoft::WRL::ComPtr<ID3D11Buffer>;
    struct Key {unsigned profile,count,start,stride,offset,vb,ib;bool operator==(const Key&)const=default;};
    Key seen[256]{},pending{};
    std::array<unsigned,32> parts{},previous{};
    unsigned partCount{},stable{};
    Vec4 tips[256]{};
    bool equipped[256]{},current[256]{};
    Vec4 Target(const WeaponRay& ray,const Matrix4& grip,unsigned profile,bool& measured)const{
        Vec4 result=FlashBase(ray,grip,profile);
        unsigned selected=0;
        float distance=-1.f;
        measured=false;
        for(unsigned i=0;i<used;i++){
            if(!equipped[i] || seen[i].profile!=profile || !tips[i].w)continue;
            auto point=MeshFlashPoint(grip,tips[i]);
            if(BoreCandidate(ray,point,distance)){result=point;measured=true;selected=seen[i].count;}
        }
#ifdef BF2VR_DIAGNOSTICS
        static unsigned previousProfile{},previousSection{};
        if(profile!=previousProfile || selected!=previousSection){
            previousProfile=profile;previousSection=selected;
            Logging::Log(std::format("[BORE_SELECT] profile={} section={} measured={} axial_mm={:.1f}",profile,selected,measured,measured?distance*1000:0.f));
        }
#endif
        return result;
    }
    void Record(unsigned count){
        if(partCount<parts.size())parts[partCount++]=count;
    }
    void Report(){
#ifdef BF2VR_DIAGNOSTICS
        std::sort(parts.begin(),parts.begin()+partCount);
        if(parts!=previous){previous=parts;stable=0;}
        else if(stable<10 && ++stable==10 && partCount){
            std::string ids;
            for(unsigned i=0;i<partCount;i++)ids+=std::to_string(parts[i])+",";
            Logging::Log(std::format("[BORE_PARTS] profile={} sections={}",boreProfile.load(),ids));
        }
#endif
        for(unsigned i=0;i<used;i++){equipped[i]=current[i];current[i]=false;}
        parts.fill(0);partCount=0;
    }
    unsigned used{};
    Buffer vertices,indices;
    void Sample(ID3D11DeviceContext* ctx,unsigned profile,unsigned count,unsigned start){
        Record(count);
        if(!profile||!count||count>65536)return;
        Buffer v,b;UINT stride{},offset{},io{};DXGI_FORMAT fmt{};
        ctx->IAGetVertexBuffers(0,1,&v,&stride,&offset);
        ctx->IAGetIndexBuffer(&b,&fmt,&io);
        if(!v||!b||fmt!=DXGI_FORMAT_R16_UINT||io||stride<12)return;
        D3D11_BUFFER_DESC vd{},bd{};v->GetDesc(&vd);b->GetDesc(&bd);
        if(vd.ByteWidth>2097152||bd.ByteWidth>1048576||start>bd.ByteWidth/2||count>bd.ByteWidth/2-start)return;
        Key key{profile,count,start,stride,offset,vd.ByteWidth,bd.ByteWidth};
        for(unsigned j=0;j<used;j++)if(seen[j]==key){current[j]=true;return;}
        if(vertices||used>=256)return;
        Microsoft::WRL::ComPtr<ID3D11Device> dev;ctx->GetDevice(&dev);
        auto stage=[&](ID3D11Buffer* src,unsigned size,Buffer& dst){
            D3D11_BUFFER_DESC d{};d.ByteWidth=size;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            if(FAILED(dev->CreateBuffer(&d,nullptr,&dst)))return false;
            ctx->CopyResource(dst.Get(),src);return true;
        };
        if(!stage(v.Get(),key.vb,vertices)||!stage(b.Get(),key.ib,indices)){vertices.Reset();indices.Reset();return;}
        pending=key;current[used]=true;seen[used++]=key;
    }
    void Poll(ID3D11DeviceContext* ctx){
        if(!vertices)return;
        D3D11_MAPPED_SUBRESOURCE v{},b{};
        if(FAILED(ctx->Map(vertices.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&v)))return;
        if(FAILED(ctx->Map(indices.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&b))){ctx->Unmap(vertices.Get(),0);return;}
        const auto k=pending;
        float lo[3]={100,100,100},hi[3]={-100,-100,-100};unsigned valid=0,raw[3]{};
        for(unsigned i=0;i<k.count;i++){
            const auto id=static_cast<const unsigned short*>(b.pData)[k.start+i];
            const size_t pos=k.offset+size_t(id)*k.stride;
            if(pos+12>k.vb)continue;
            const auto* src=static_cast<const char*>(v.pData)+pos;
            if(!i)memcpy(raw,src,12);
            unsigned short packed[4];memcpy(packed,src,sizeof(packed));
            if((packed[3]&0x7fff)!=0x3c00)continue;
            float xyz[3];
            for(int a=0;a<3;a++)xyz[a]=DirectX::PackedVector::XMConvertHalfToFloat(packed[a]);
            if(!(fabs(xyz[0])<4 && fabs(xyz[1])<4 && fabs(xyz[2])<4))continue;
            for(int a=0;a<3;a++){lo[a]=(std::min)(lo[a],xyz[a]);hi[a]=(std::max)(hi[a],xyz[a]);}
            ++valid;
        }
        if(valid==k.count && hi[2]>.1f && hi[2]<2.f){
            float left=10,right=-10,bottom=10,top=-10;
            for(unsigned i=0;i<k.count;i++){
                const auto id=static_cast<const unsigned short*>(b.pData)[k.start+i];
                unsigned short packed[4];
                memcpy(packed,static_cast<const char*>(v.pData)+k.offset+size_t(id)*k.stride,8);
                using DirectX::PackedVector::XMConvertHalfToFloat;
                if(XMConvertHalfToFloat(packed[2])<hi[2]-.002f)continue;
                float x=XMConvertHalfToFloat(packed[0]),y=XMConvertHalfToFloat(packed[1]);
                left=(std::min)(left,x);right=(std::max)(right,x);
                bottom=(std::min)(bottom,y);top=(std::max)(top,y);
            }
            if(right>left && top>bottom && fabs(left+right)<.05f){
                tips[used-1]={(left+right)*.5f,(top+bottom)*.5f,hi[2],1};
#ifdef BF2VR_DIAGNOSTICS
                Logging::Log(std::format("[BORE_TIP] profile={} section={} xyz={:.4f},{:.4f},{:.4f}",k.profile,k.count,tips[used-1].x,tips[used-1].y,hi[2]));
#endif
            }
        }
        ctx->Unmap(vertices.Get(),0);ctx->Unmap(indices.Get(),0);vertices.Reset();indices.Reset();
#ifdef BF2VR_DIAGNOSTICS
        Logging::Log(std::format("[BORE_MESH] profile={} section={}/{} stride={} valid={} bounds=({:.4f},{:.4f},{:.4f})..({:.4f},{:.4f},{:.4f}) sample={:x}/{:x}/{:x}",k.profile,k.count,k.start,k.stride,valid,lo[0],lo[1],lo[2],hi[0],hi[1],hi[2],raw[0],raw[1],raw[2]));
#endif
    }
} barrelSurvey;
WeaponMotion weaponMotion;
WeaponRay barrelRay{};Matrix4 barrelGrip{};Vec2 barrelAim{};uintptr_t barrelWeapon{};
bool barrelValid=false,automaticCooling=false;
uint64_t barrelRevision=0;
int barrelEye=-1;
bool AllowGameplayHudTransform();
std::atomic_bool hideGameReticle=false;
bool squareBackbuffer=false;
bool ControllerOwnsWeapon(bool ready) {
    static WeaponInput input;
    using A=ActionsService;
    const auto& hand=A::handLocations[1];
    const auto& p=hand.pose.position;
    const auto& q=hand.pose.orientation;
    const WeaponInput::Pose pose{p.x,p.y,p.z,q.x,q.y,q.z,q.w};
    constexpr auto flags=XR_SPACE_LOCATION_POSITION_TRACKED_BIT|XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT;
    const bool valid=ready && OpenXRService::xrFocused && A::handValid[1] && (hand.locationFlags&flags)==flags;
    const auto stick=[](const auto& a){return a.isActive && std::hypot(a.currentState.x,a.currentState.y)>.22f;};
    const auto pressed=[](const auto& a){return a.isActive && a.currentState>.35f;};
    bool controls=stick(A::walkValue)||stick(A::lookValue)||pressed(A::jumpValue)||pressed(A::crouchValue)
        ||pressed(A::leftAbilityValue)||pressed(A::rightAbilityValue);
    for(int i=0;i<2;++i)
        controls=controls||pressed(A::triggerValue[i])||pressed(A::gripValue[i])||pressed(A::stickClick[i]);
    const bool desktop=MenuInput::desktopActivity.exchange(false) && GetForegroundWindow()==D3DService::gameWindow
        && !VrOptions::IsVisible() && AllowGameplayHudTransform();
    return input.Update(GetTickCount64(),desktop,controls,valid?&pose:nullptr);
}
Matrix4 leftMotion{},rightMotion{},stereoEyeChange{};
ShoulderSlot shoulder;
float rightFocal=0;
uint64_t gloveUntil=0;
float leftFocal=0;
void UpdateLeftGlove() {
    leftFocal=0;
    const auto& hand=ActionsService::handLocations[0];
    constexpr auto flags=XR_SPACE_LOCATION_POSITION_TRACKED_BIT|XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT;
    if(!WeaponProbe::tracking || !ActionsService::handValid[0] || (hand.locationFlags&flags)!=flags ||
       (VrOptions::IsVisible() && !VrOptions::HandPage()) || !AllowGameplayHudTransform())return;
    XrView view{XR_TYPE_VIEW};view.pose=hand.pose;
    const auto grip=fromOpenXR(view);
    if(!ValidRigid(grip) || !ValidRigid(BF2Service::viewMatrix))return;
    leftMotion=WeaponProbe::LeftMotion(BF2Service::viewMatrix,grip,Runtime::worldUnitsPerMeter.load());
    if(ValidRigid(leftMotion))leftFocal=1.f/std::tan(Runtime::cameraFov.load()*.00872664626f);
}
void UpdateWeaponMotion(bool ready) {
    if(GetForegroundWindow()==D3DService::gameWindow && (GetAsyncKeyState('R')&0x8000))
        ventUntil=GetTickCount64()+1400;
    barrelValid=false;
    rightFocal=0;
    const bool hadGlove=GetTickCount64()<gloveUntil;
    weaponProbe.stowed=false;
    uintptr_t localPlayer=0;
#ifdef BF2VR_DIAGNOSTICS
    const bool wasTracking=WeaponProbe::tracking;
#endif
    WeaponProbe::tracking=false;
    if(!WeaponProbe::requested)weaponMotion.calibrated=false;
    else if(ControllerOwnsWeapon(ready) && OpenXRService::xrFocused && OpenXRService::poseTracked &&
            ActionsService::handValid[1]) {
        const auto& location=ActionsService::handLocations[1];
        constexpr auto tracked=XR_SPACE_LOCATION_POSITION_TRACKED_BIT|XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT;
        XrView grip{XR_TYPE_VIEW};grip.pose=location.pose;
        const bool absolute=WeaponMotion::requestedMode.load()&WeaponMotion::Absolute;
        const auto& aim=ActionsService::weaponDirection;
        const bool pointing=(aim.locationFlags&XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT)!=0;
        if(absolute && pointing)grip.pose.orientation=aim.pose.orientation;
        Matrix4 delta{};
        if((!absolute || pointing) && (location.locationFlags&tracked)==tracked &&
           (weaponMotion.calibrated || OpenXRService::RenderEye()==0) &&
           weaponMotion.Sample(BF2Service::headCenterMatrix,BF2Service::viewMatrix,
                               fromOpenXR(grip),Runtime::worldUnitsPerMeter.load(),delta,OpenXRService::xrFrameState.predictedDisplayTime)) {
            const float focal=(weaponMotion.pairMode&WeaponMotion::WorldProjection) ?
                1.f/std::tan(Runtime::cameraFov.load()*.00872664626f) : 0.f;
            weaponProbe.SetMotion(delta,(weaponMotion.pairMode&WeaponMotion::PreserveOrigin)!=0,focal,
                (weaponMotion.pairMode&WeaponMotion::ControllerOrientation)!=0);
            WeaponProbe::tracking=true;
            const int profile=GripProfiles::active.load();
            boreProfile=profile>=0 && profile<GripProfiles::count?GripProfiles::ids[profile]:0;
            WeaponRay ray{};Matrix4 model{},muzzle{};
            if(profile>=0 && profile<GripProfiles::count &&
               (weaponMotion.pairMode&WeaponMotion::ControllerOrientation) &&
               (weaponMotion.pairMode&WeaponMotion::ModelGrip) &&
               BF2Service::WeaponPoses(model,muzzle,barrelWeapon,&localPlayer) && MakeWeaponRay(delta,model,muzzle,ray) && PreviewAim(ray,focal,barrelAim)) {
                barrelRevision=OpenXRService::poseRevision;
                barrelEye=OpenXRService::RenderEye();
                barrelRay=ray;barrelGrip=delta;barrelValid=true;
            }
        }
    }
#ifdef BF2VR_DIAGNOSTICS
    if(barrelValid){
        static int previousProfile=-1;
        const int active=GripProfiles::active.load();
        if(active>=0 && active<GripProfiles::count && active!=previousProfile){
            previousProfile=active;
            Logging::Log(std::format("[BOLT] weapon profile={}",GripProfiles::ids[active]));
        }
    }
#endif
    shoulder.Begin(localPlayer);
    const auto& squeezeRight=ActionsService::gripValue[1];
    const auto& rightLocation=ActionsService::handLocations[1];
    XrView raw{XR_TYPE_VIEW};raw.pose=rightLocation.pose;
    const auto controller=fromOpenXR(raw);
    const bool eligible=WeaponProbe::tracking && hadGlove && boreProfile.load()!=0 &&
                        ValidRigid(controller) && AllowGameplayHudTransform();
    static AbilityGrab grabs[2];
    const auto& hands=ActionsService::handLocations;
    const auto point=[](const XrVector3f& v){return Vec4{v.x,v.y,v.z,1};};
    const bool gameplay=WeaponProbe::tracking && !VrOptions::IsVisible() &&
        GetForegroundWindow()==D3DService::gameWindow && AllowGameplayHudTransform();
    static ThrowMotion throws[2];
    static int holding=-1;
    int ability=0;
    for(int i=0;i<2;++i) {
        const auto& grip=ActionsService::gripValue[i];
        const bool valid=gameplay && grip.isActive && ActionsService::handValid[i] &&
            (hands[i].locationFlags&XR_SPACE_LOCATION_POSITION_TRACKED_BIT);
        const bool reserved=i==0 && (weaponMotion.support.held ||
            (barrelValid && point(hands[0].pose.position).y>controller.o.y+.20f &&
             std::hypot(hands[0].pose.position.x-controller.o.x,hands[0].pose.position.z-controller.o.z)<.15f));
        const int slot=grabs[i].Update(valid,BF2Service::headCenterMatrix,
            point(hands[i].pose.position),grip.currentState,reserved);
        if(throwProbe){
            auto& history=throws[i];
            if(!valid){
                history.count=0;
                if(holding==i)holding=-1;
                continue;
            }
            const auto pos=point(hands[i].pose.position);
            history.Record(OpenXRService::xrFrameState.predictedDisplayTime,pos);
            if(holding==i && grip.currentState<.30f){
                holding=-1;
                Vec4 speed{};
                if(history.Velocity(speed)) {
                    Logging::Log(std::format("[Throw] hand={} samples={} velocity=({:.2f},{:.2f},{:.2f}) m/s",i,history.count,speed.x,speed.y,speed.z));
                    ability=1;
                } else Logging::Log("[Throw] Insufficient continuous tracking, cancelled");
            }
            if(holding>=0 || ability)continue;
            if(slot==1){
                holding=i;
                Logging::Log(std::format("[Throw] left hip held by hand {}",i));
                continue;
            }
        }
        if(!ability)ability=slot;
    }
    if(ability)MenuInput::RequestAbility(ability);
    const bool abilityWeapon=IsAssaultAbility(boreProfile.load());
    if(shoulder.Update(eligible && !abilityWeapon && !grabs[1].consumed && squeezeRight.isActive && !VrOptions::IsVisible(),
                       BF2Service::headCenterMatrix,controller.o,squeezeRight.currentState,GetTickCount64()))
        Logging::Log(shoulder.equipped?"[HANDS] Weapon drawn":"[HANDS] Weapon stowed");
    if(eligible){
        rightMotion=WeaponProbe::RightMotion(BF2Service::viewMatrix,controller,Runtime::worldUnitsPerMeter.load());
        rightFocal=1.f/std::tan(Runtime::cameraFov.load()*.00872664626f);
        weaponProbe.stowed=!abilityWeapon && !shoulder.equipped;
        if(weaponProbe.stowed)barrelValid=false;
    }
    MenuInput::weaponStowed=weaponProbe.stowed;
    UpdateLeftGlove();
    const auto& leftGrip=ActionsService::gripValue[0];
    weaponMotion.support.Update(!grabs[0].consumed && leftFocal>0 && !VrOptions::IsVisible() && leftGrip.isActive &&
        boreProfile.load()!=0 && barrelValid,leftGrip.currentState,barrelGrip,leftMotion,
        Runtime::worldUnitsPerMeter.load());
    static VentTap tap;
    if(tap.Update(!grabs[0].consumed && !weaponProbe.stowed && leftFocal>0 && !weaponMotion.support.held &&
                  !VrOptions::IsVisible() && leftGrip.isActive && GetTickCount64()>=ventUntil.load(),
                  leftGrip.currentState,point(hands[0].pose.position),point(hands[1].pose.position),
                  OpenXRService::xrFrameState.predictedDisplayTime))
        MenuInput::RequestVent();
    hideGameReticle=barrelValid;
    automaticCooling=barrelValid && BF2Service::CoolingActive(barrelWeapon);
    BF2Service::PrepareFlashGrip(barrelValid?barrelWeapon:0,barrelGrip);
    if(!WeaponProbe::tracking)weaponMotion.calibrated=false;
#ifdef BF2VR_DIAGNOSTICS
    if(wasTracking!=WeaponProbe::tracking)
        Logging::Log(WeaponProbe::tracking?"[WEAPON] Right grip tracking active":"[WEAPON] Native view restored");
#endif
}

std::atomic_bool auditActive=false;
bool auditPending=false;
bool startupSelection=false;
bool autoHudDiscovery=false;
unsigned startupFrames=0;
HudStartupSelection startupConfirmation;
unsigned auditMethods=0, auditDrawCount=0;
#ifdef BF2VR_DIAGNOSTICS
std::filesystem::path auditFile;
#endif
std::vector<Microsoft::WRL::ComPtr<ID3D11RenderTargetView>> selectableSurfaces;
Microsoft::WRL::ComPtr<ID3D11Resource> selectedHudResource;
Microsoft::WRL::ComPtr<ID3D11RenderTargetView> selectedHudTarget;
std::atomic<ID3D11RenderTargetView*> selectedHudTargetKey{nullptr};
Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> selectedHudView;
std::unique_ptr<HudTransform> hudTransform,menuTransform;
float compiledMenuScale=0;
std::string pendingHudShader;
std::atomic_bool hudEnabled=false;
bool hudHookReady=false;
thread_local bool insideHudTransform=false;
std::array<bool,D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT> hudSlots{};
std::atomic_bool hudMayBeBound=false;
#ifdef BF2VR_DIAGNOSTICS
std::filesystem::path hudPreviewFile;
#endif
struct HudProcessingGuard { HudProcessingGuard(){insideHudTransform=true;}~HudProcessingGuard(){insideHudTransform=false;} };
#ifdef BF2VR_DIAGNOSTICS
void SaveHudPreview() {
    if(hudPreviewFile.empty() || !Runtime::desktopAuditOnly)return;
    auto file=hudPreviewFile;hudPreviewFile.clear();EyePixels pixels;
    const HRESULT hr=ReadEyePixels(D3DService::pDevice,D3DService::pContext,hudTransform->Target(),pixels);
    if(FAILED(hr)) { Logging::Log("[HUD_TRANSFORM] Preview readback failed",static_cast<int>(hr));return; }
    auto rgbFile=file;rgbFile.replace_extension(".ppm");auto alphaFile=file;alphaFile.replace_extension(".pgm");
    std::ofstream rgb(rgbFile,std::ios::binary),alpha(alphaFile,std::ios::binary);
    rgb << "P6\n" << pixels.width << " " << pixels.height << "\n255\n";
    rgb.write(reinterpret_cast<const char*>(pixels.rgb.data()),static_cast<std::streamsize>(pixels.rgb.size()));
    alpha << "P5\n" << pixels.width << " " << pixels.height << "\n255\n";
    alpha.write(reinterpret_cast<const char*>(pixels.alpha.data()),static_cast<std::streamsize>(pixels.alpha.size()));
    if(!rgb || !alpha)throw std::runtime_error("HUD preview write failed");
    Logging::Log(std::format("[HUD_TRANSFORM] Preview saved {}; nonzero alpha pixels={}",rgbFile.string(),std::count_if(pixels.alpha.begin(),pixels.alpha.end(),[](auto x){return x!=0;})));
}
#endif
HudMenuGuard hudMenuGuard;
uint64_t uiPlacementFrame=0,uiCursorFrame=~0ull;
uint64_t lastHudProducer=0,lastHudBinding=0,nextHudDiscovery=0;
UINT knownHudSlot=D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT;
bool uiCursorAllowed=false;

Microsoft::WRL::ComPtr<ID3D11RenderTargetView> hudOverlayTarget;
Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> hudOverlayView;
uint64_t hudOverlayFrame=~0ull;
Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> pairHud;
uint64_t pairHudFrame=~0ull;

HRESULT PrepareHudOverlay(ID3D11DeviceContext* context,ID3D11RenderTargetView* native) {
    if(!hudOverlayTarget || !hudOverlayView) {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture,overlay;
        const HRESULT query=selectedHudResource.As(&texture);
        if(FAILED(query))return query;
        D3D11_TEXTURE2D_DESC desc{};texture->GetDesc(&desc);
        D3D11_RENDER_TARGET_VIEW_DESC targetDesc{};native->GetDesc(&targetDesc);
        if(desc.SampleDesc.Count!=1 || desc.ArraySize!=1 || desc.MipLevels!=1 ||
            targetDesc.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D)return E_NOTIMPL;
        desc.Format=targetDesc.Format;
        desc.Usage=D3D11_USAGE_DEFAULT;desc.CPUAccessFlags=desc.MiscFlags=0;
        desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        auto* device=D3DService::pDevice;
        HRESULT hr=device->CreateTexture2D(&desc,nullptr,&overlay);if(FAILED(hr))return hr;
        hr=device->CreateRenderTargetView(overlay.Get(),nullptr,&hudOverlayTarget);if(FAILED(hr))return hr;
        hr=device->CreateShaderResourceView(overlay.Get(),nullptr,&hudOverlayView);if(FAILED(hr))return hr;
    }
    if(hudOverlayFrame!=uiPlacementFrame) {
        const float transparent[4]{};
        context->ClearRenderTargetView(hudOverlayTarget.Get(),transparent);
        hudOverlayFrame=uiPlacementFrame;
    }
    return S_OK;
}

bool AllowGameplayHudTransform() {
    const bool focused=GetForegroundWindow()==D3DService::gameWindow;
    CURSORINFO cursor{};cursor.cbSize=sizeof(cursor);
    const bool valid=focused && GetCursorInfo(&cursor);
    const bool allowed=hudMenuGuard.Observe(focused,valid,(cursor.flags&CURSOR_SHOWING)!=0);
    static bool previous=false;
    if(allowed!=previous) {
        previous=allowed;Logging::Log(allowed ? "[HUD_MENU] Gameplay cursor hidden: HUD transform allowed" : "[HUD_MENU] Visible cursor or query failure: native interactive UI retained");
    }
    return allowed;
}
template<class Draw> void ExecuteHudDraw(ID3D11DeviceContext* context,Draw&& draw) {
    if(insideHudTransform || context!=D3DService::pContext || !Runtime::enabled || !hudEnabled || !hudMayBeBound) { draw();return; }
    std::lock_guard lock(Runtime::mutex);
    if(!Runtime::enabled) {draw();return;}
    const bool overlayReady=hudOverlayFrame==uiPlacementFrame && hudOverlayView;
    const bool menuMode=!overlayReady && !AllowGameplayHudTransform();
    if(menuMode && !MenuInput::CanScaleMenu()) { MenuInput::SetVisualActive(false);draw();return; }
    if(!menuMode)MenuInput::SetVisualActive(false);
    bool issued=false;
    try {
        HudProcessingGuard guard;
        if(!selectedHudResource) { issued=true;draw();return; }
        if(!hudTransform) {
            auto made=std::make_unique<HudTransform>();
            if(FAILED(made->Initialize(D3DService::pDevice,context))) { issued=true;draw();return; }
            hudTransform=std::move(made);
        }
        if(!pendingHudShader.empty()) {
            std::string error;const HRESULT hr=hudTransform->SetShader(pendingHudShader,error);pendingHudShader.clear();
            Logging::Log(SUCCEEDED(hr)?"[HUD_TRANSFORM] Shader reloaded":"[HUD_TRANSFORM] Shader rejected; previous retained",static_cast<int>(hr));
            if(FAILED(hr))Logging::Log(error.substr(0,1024));
        }
        HudTransform* processor=hudTransform.get();
        if(menuMode) {
            if(!menuTransform) {
                auto made=std::make_unique<HudTransform>();
                if(FAILED(made->Initialize(D3DService::pDevice,context))) { MenuInput::SetVisualActive(false);issued=true;draw();return; }
                menuTransform=std::move(made);
            }
            const float factor=MenuInput::Scale();
            if(compiledMenuScale!=factor) {
                const std::string code=BuildMenuShader(factor);
                std::string errors;
                if(FAILED(menuTransform->SetShader(code,errors))) { MenuInput::SetVisualActive(false);Logging::Log("[MENU_INPUT] Menu shader failed; native menu retained");issued=true;draw();return; }
                compiledMenuScale=factor;
            }
            float cursor[4]={-1,-1,0,0};
            if(!Runtime::desktopAuditOnly)MenuInput::PhysicalCursor(cursor);
            if(FAILED(menuTransform->SetCursor(cursor))) { MenuInput::SetVisualActive(false);issued=true;draw();return; }
            processor=menuTransform.get();
        }
        for(UINT slot=0;slot<hudSlots.size();++slot)if(hudSlots[slot]) {
            HudDrawBinding binding;const HRESULT hr=binding.Prepare(context,*processor,selectedHudResource.Get(),slot,overlayReady?hudOverlayView.Get():nullptr);
            if(hr==S_FALSE)continue;
            if(FAILED(hr)) { hudEnabled=false;MenuInput::SetVisualActive(false);Logging::Log("[HUD_TRANSFORM] Draw preparation failed; native HUD retained",static_cast<int>(hr));break; }
#ifdef BF2VR_DIAGNOSTICS
            if(!menuMode)SaveHudPreview();
            static auto last=Timing::Clock::time_point{};static unsigned draws=0;++draws;
            if(Timing::Clock::now()-last>=std::chrono::seconds(5)) { last=Timing::Clock::now();Logging::Log(std::format("[HUD_TRANSFORM] Consumer draws processed={} since previous report",draws));draws=0; }
#endif
            if(PairCapture::preview) {
                context->PSGetShaderResources(slot,1,pairHud.ReleaseAndGetAddressOf());
                pairHudFrame=uiPlacementFrame;
            }
            issued=true;draw();MenuInput::SetVisualActive(menuMode);return;
        }
        issued=true;draw();
    } catch(const std::exception& error) {
        hudEnabled=false;MenuInput::SetVisualActive(false);Logging::Log(std::string("[HUD_TRANSFORM] Draw processing stopped; native retained: ")+error.what());
        if(!issued)draw();
    }
}

std::unordered_map<ID3D11DeviceContext*,std::unique_ptr<UiAnchorTransform>> uiAnchors;
bool uiAnchorFailed=false;
Vec2 uiFrameAim{};bool uiFrameAimValid=false,uiFrameReproject=false;float uiFrameMapping[12]{};
template<class Draw> void ExecuteAnchoredUiDraw(ID3D11DeviceContext* context,unsigned kind,unsigned start,int base,Draw&& draw) {
    if(!Runtime::enabled || !hudEnabled || context!=D3DService::pContext) {draw();return;}
    auto* key=selectedHudTargetKey.load();if(!key) {draw();return;}
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target;context->OMGetRenderTargets(1,&target,nullptr);
    if(target.Get()!=key) {draw();return;}
    std::lock_guard lock(Runtime::mutex);
    if(!Runtime::enabled || !selectedHudResource || selectedHudTargetKey.load()!=key) {draw();return;}
    lastHudProducer=uiPlacementFrame;
    if(uiCursorFrame!=uiPlacementFrame) {
        uiCursorFrame=uiPlacementFrame;uiCursorAllowed=Runtime::hudAnchorsEnabled && AllowGameplayHudTransform();
        uiFrameAim={};uiFrameAimValid=uiFrameReproject=false;
    }
    if(!uiCursorAllowed) {draw();return;}
    if(uiAnchorFailed) {draw();return;}
    Microsoft::WRL::ComPtr<ID3D11DeviceContext1> context1;if(FAILED(context->QueryInterface(IID_PPV_ARGS(&context1)))) {draw();return;}
    ID3D11Buffer* rawConstants[3]{};UINT constantOffsets[3]{},constantCounts[3]{};
    context1->VSGetConstantBuffers1(0,3,rawConstants,constantOffsets,constantCounts);
    Microsoft::WRL::ComPtr<ID3D11Buffer> original,auxiliary,scene;
    original.Attach(rawConstants[0]);auxiliary.Attach(rawConstants[1]);scene.Attach(rawConstants[2]);
    const UINT first=constantOffsets[0],count=constantCounts[0];
    ID3D11Buffer* rawVertices[3]{};UINT strides[3]{},offsets[3]{};
    context->IAGetVertexBuffers(0,3,rawVertices,strides,offsets);
    Microsoft::WRL::ComPtr<ID3D11Buffer> vertex,auxVertex,transformVertex,index;
    vertex.Attach(rawVertices[0]);auxVertex.Attach(rawVertices[1]);transformVertex.Attach(rawVertices[2]);
    const UINT stride=strides[0],offset=offsets[0];
    const bool worldLayer=auxiliary && scene && auxVertex && transformVertex && UiAnchorTransform::WorldLayer(constantCounts[1],constantCounts[2],strides[1],strides[2]);
    const bool aimCandidate=UiAnchorTransform::AimLayer(worldLayer,count,stride);
    if((worldLayer || aimCandidate) && !uiFrameAimValid) {
#ifdef BF2VR_DIAGNOSTICS
        if(Runtime::desktopAuditOnly) {uiFrameAim={Runtime::hudTestAimX.load(),Runtime::hudTestAimY.load()};uiFrameAimValid=true;}
        else
#endif
        {
            uiFrameAimValid=BF2Service::HudAim(uiFrameAim);
            uiFrameReproject=Runtime::hudMarkerReprojection && BF2Service::HudReprojection(uiFrameMapping);

            static auto last=Timing::Clock::time_point{};
            const auto now=Timing::Clock::now();
            if(now-last>=std::chrono::seconds(5)) {
                last=now;
                Logging::Log(std::format("[HUD_ANCHOR] Aim valid={} NDC=({:.3f},{:.3f}) marker reprojection={}",
                    uiFrameAimValid,uiFrameAim.x,uiFrameAim.y,uiFrameReproject));
            }

        }
    }
    if(worldLayer && Runtime::hudMarkerReprojection && !uiFrameReproject && !Runtime::desktopAuditOnly) {draw();return;}
    bool suppressAim=false;

    suppressAim=hideGameReticle.load();

    const bool aimLayer=(suppressAim || uiFrameAimValid) && aimCandidate;
    if(!original || !vertex || (stride!=32 && stride!=40 && stride!=56) || count<5 || count>64 || (!worldLayer && !aimLayer)) {draw();return;}
    // Preserve the game's render pass for unsupported target layouts.
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depth;
    ID3D11RenderTargetView* targets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
    context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT,targets,&depth);
    bool singleTarget=true;
    for(UINT slot=0;slot<D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT;++slot) {
        if(!targets[slot])continue;
        if(slot!=0)singleTarget=false;
        targets[slot]->Release();
    }
    D3D11_DEPTH_STENCIL_DESC depthDesc{};
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> depthState;
    if(depth) {
        context->OMGetDepthStencilState(&depthState,nullptr);
        if(depthState)depthState->GetDesc(&depthDesc);
    }
    if(!singleTarget || !HudOverlayDepthIndependent(depth.Get()!=nullptr,depthState?&depthDesc:nullptr)) {
        static bool reported=false;
        if(!reported) {
            reported=true;
            Logging::Log(std::format("[HUD_ANCHOR] Native fallback for unsupported targets: single={} depth_view={} depth_enabled={} stencil_enabled={}",
                singleTarget,depth.Get()!=nullptr,depthState?depthDesc.DepthEnable!=FALSE:true,
                depthState?depthDesc.StencilEnable!=FALSE:false));
        }
        draw();return;
    }
    UINT indexOffset=0;DXGI_FORMAT indexFormat{};context->IAGetIndexBuffer(&index,&indexFormat,&indexOffset);
    auto& transform=uiAnchors[context];
    if(!transform) {
        auto made=std::make_unique<UiAnchorTransform>();std::string error;const HRESULT hr=made->Initialize(D3DService::pDevice,context,error);
        if(FAILED(hr)) {uiAnchorFailed=true;Logging::Log("[HUD_ANCHOR] GPU initialization failed; fixed HUD retained",static_cast<int>(hr));if(!error.empty())Logging::Log(error);draw();return;}
        transform=std::move(made);
    }
    UiAnchorTransform::Parameters p;p.vertexOffset=offset;p.stride=stride;p.baseVertex=base;p.scale=Runtime::hudScale;p.splitLayers=1;
    p.indexed=kind==1 || kind==2;
    if(p.indexed) {
        if(!index || (indexFormat!=DXGI_FORMAT_R16_UINT && indexFormat!=DXGI_FORMAT_R32_UINT)) {draw();return;}
        p.indexBits=indexFormat==DXGI_FORMAT_R16_UINT?16:32;p.indexOffset=indexOffset+start*(p.indexBits/8);
    } else p.baseVertex=static_cast<int>(start);
    p.worldEnabled=worldLayer?1.f:0.f;p.aimEnabled=aimLayer?1.f:0.f;
    p.aimX=suppressAim?8.f:uiFrameAim.x;p.aimY=suppressAim?8.f:uiFrameAim.y;
    if(worldLayer && uiFrameReproject) {
        p.worldReproject=1;memcpy(p.worldX,uiFrameMapping,16);memcpy(p.worldY,uiFrameMapping+4,16);memcpy(p.worldW,uiFrameMapping+8,16);
    }
    HRESULT hr;
    { HudProcessingGuard guard;hr=transform->Prepare(original.Get(),first,count,vertex.Get(),index.Get(),p); }
    if(FAILED(hr)) {uiAnchorFailed=true;Logging::Log("[HUD_ANCHOR] Placement preparation failed; fixed HUD retained",static_cast<int>(hr));draw();return;}
    hr=PrepareHudOverlay(context,target.Get());
    if(FAILED(hr)) {uiAnchorFailed=true;Logging::Log("[HUD_ANCHOR] Overlay target setup failed; native HUD retained",static_cast<int>(hr));draw();return;}
    static bool overlayLogged=false;
    if(!overlayLogged) {
        overlayLogged=true;
        Logging::Log(std::format("[HUD_ANCHOR] Split HUD draw active; inactive native depth view bound={}",depth.Get()!=nullptr));
    }
    auto* replacement=transform->Constant();
    UINT nativeOffset=64;context1->VSSetConstantBuffers1(0,1,&replacement,&nativeOffset,&count);
    struct Restore {ID3D11DeviceContext1* ctx;ID3D11Buffer* buffer;UINT first,count;~Restore(){ctx->VSSetConstantBuffers1(0,1,&buffer,&first,&count);}} restore{context1.Get(),original.Get(),first,count};
    draw();
    auto* overlay=hudOverlayTarget.Get();
    context->OMSetRenderTargets(1,&overlay,nullptr);
    UINT overlayOffset=0;context1->VSSetConstantBuffers1(0,1,&replacement,&overlayOffset,&count);
    draw();
    auto* native=target.Get();
    context->OMSetRenderTargets(1,&native,depth.Get());
}

thread_local bool insideNativeDraw=false;
#ifdef BF2VR_DIAGNOSTICS
SafetyHookInline indirectHooks[4];
template<unsigned Slot> void TraceIndirect(ID3D11DeviceContext* ctx,ID3D11Buffer* args,UINT offset){
    if(Runtime::enabled && !insideNativeDraw)
        FlashTrace::Draw(ctx,ctx==D3DService::pContext,4+(Slot%2),0,0,offset,0,0);
    if constexpr(Slot==1){
        if(Runtime::enabled && !insideNativeDraw && ctx==D3DService::pContext)
            FlashTrace::CaptureArgs(ctx,args,offset);
    }
    indirectHooks[Slot].unsafe_call<void>(ctx,args,offset);
}
#endif
template<class Draw> void DispatchUiDraw(ID3D11DeviceContext* context,unsigned kind,unsigned count,unsigned instances,unsigned start,int base,[[maybe_unused]] unsigned first,Draw&& original) {
    if(!Runtime::enabled || insideNativeDraw) {original();return;}
    bool lighting=false;
    if((count==3 || count==6) && context==D3DService::pContext &&
       (PairCapture::trace.frame || PairCapture::trigger.load())) {
        auto& trace=PairCapture::trace;
        const auto before=trace.used;
        trace.Draw(context,count);
        if(trace.used>before) {
            const auto stage=trace.samples[before].stage;
            lighting=stage==PairCapture::Stage::Lighting;
            if(lighting && PairCapture::weaponTrim.load()>0) {
                ++PairCapture::weaponSlot;
                if(PairCapture::weaponSlot==1 && PairCapture::preview && WeaponProbe::tracking) {
                    weaponProbe.BeginRightEye(stereoEyeChange);
                    if(leftFocal>0)leftMotion=ComposeRigid(stereoEyeChange,leftMotion);
                    if(rightFocal>0)rightMotion=ComposeRigid(stereoEyeChange,rightMotion);
                }
            }
            if(lighting || stage==PairCapture::Stage::ToneMap)
                LightingCapture::pair.Boundary(context,!lighting,trace.frame,trace.age);
        }
    }
    if(context==D3DService::pContext && NativeEye::enabled && (NativeEye::frames==120 || NativeEye::frames==180 || NativeEye::frames==240))
        NativeEye::sample.Draw(context,count);
    struct CaptureAfter {
        ID3D11DeviceContext* ctx;
        ~CaptureAfter(){if(ctx)LightingCapture::pair.AfterDraw(ctx,PairCapture::trace.frame,PairCapture::trace.age);}
    } captureAfter{lighting?context:nullptr};
    struct Guard {Guard(){insideNativeDraw=true;}~Guard(){insideNativeDraw=false;}} guard;
#ifdef BF2VR_DIAGNOSTICS
    if(rotation.active.load(std::memory_order_relaxed))
        (context==D3DService::pContext?rotation.draws:rotation.deferred).fetch_add(1,std::memory_order_relaxed);
    FlashTrace::Draw(context,context==D3DService::pContext,kind,count,instances,start,base,first);
#endif
    if(kind==2 && FlashAnchor::Matches(count,true) &&
       (count>=96 || (count<=54 && boreProfile.load()==23106) || (!automaticCooling && GetTickCount64()>=ventUntil.load())) && instances==1 && !base && !first &&
       context==D3DService::pContext && barrelValid && WeaponProbe::tracking &&
       barrelRevision==OpenXRService::poseRevision && barrelEye==OpenXRService::RenderEye() &&
#ifdef BF2VR_DIAGNOSTICS
       !(GetAsyncKeyState(VK_F4)&0x8000) &&
#endif
       flashAnchorReady){
        Vec4 tip{},spawn{};
        auto trackedDraw=[&]{
#ifdef BF2VR_DIAGNOSTICS
            FlashTrace::Corrected(context,count);
#endif
            original();
        };
        Vec4 clusterTip{};
        bool measured{};
        const auto basePoint=barrelSurvey.Target(barrelRay,barrelGrip,boreProfile.load(),measured);
        auto ahead=WeaponRay{basePoint,barrelRay.direction}.At(.20f);
        unsigned mode{};
        if(BF2Service::FlashTarget(barrelWeapon,basePoint,tip,spawn,&ahead,&clusterTip,measured,boreProfile.load()==23106,&mode)){
            if(flashAnchor.Run(count,start,tip.x,tip.y,tip.z,trackedDraw,nullptr,&spawn.x,
                clusterTip.w?&clusterTip.x:nullptr,mode==3,&clusterTip.x,mode))return;
        }
    }
    if(kind==2 && count && count<=240 && count%6==0 && instances==1 && !base && !first &&
       context==D3DService::pContext && barrelValid && WeaponProbe::tracking &&
       barrelRevision==OpenXRService::poseRevision && barrelEye==OpenXRService::RenderEye() &&
#ifdef BF2VR_DIAGNOSTICS
       !(GetAsyncKeyState(VK_F2)&0x8000) &&
#endif
       flashAnchorReady && (automaticCooling || GetTickCount64()<ventUntil.load())){
        static uint64_t revision{};
        static int eye=-1;
        static uintptr_t weapon{};
        static Matrix4 source{},target{};
        static bool valid=false;
        if(revision!=barrelRevision||eye!=barrelEye||weapon!=barrelWeapon){
            revision=barrelRevision;eye=barrelEye;weapon=barrelWeapon;
            valid=BF2Service::VentPose(weapon,barrelGrip,source,target);
        }
        if(valid){
            const auto m=ComposeRigid(target,InverseRigid(source));
            const FlashAnchor::Vent pose{{source.o.x,source.o.y,source.o.z,1},
                {m.x.x,m.x.y,m.x.z,0},{m.y.x,m.y.y,m.y.z,0},{m.z.x,m.z.y,m.z.z,0}};
            if(flashAnchor.Run(count,start,target.o.x,target.o.y,target.o.z,original,&pose))return;
        }
    }
#ifdef BF2VR_DIAGNOSTICS
    MarkerGeometryAudit::Draw(context,kind,count,instances,start,base,first);
    if(Runtime::desktopAuditOnly && context==D3DService::pContext && kind==2 &&
       instances==1 && base==0 && first==0 && visibilityProbe.Hide(context,count,start))return;
#endif
    const bool preview=Runtime::desktopAuditOnly && WeaponProbe::until.load()!=0 &&
                       GetTickCount64()<WeaponProbe::until.load();
    // Resolve known arms before weapon sections or optional accessory probes.
    // Both indexed paths occur in first-person passes. The shader verifies the
    // local camera so third-person and other soldiers keep their normal meshes.
    const bool tracked=WeaponProbe::tracking;
    if(abilityProbe && context==D3DService::pContext && (kind==1 || kind==2) &&
       instances==1 && !base && !first && count>=12 && PairCapture::weaponSlot==0) {
        static uint64_t last=0,frame=~0ull;
        static unsigned step=0,rows=0;
        const auto event=abilityStart.load();
        if(event!=last){last=event;step=0;frame=~0ull;}
        constexpr unsigned times[]={0,400,1200,3500,6500};
        if(event && step<std::size(times) && frame!=uiPlacementFrame && GetTickCount64()-event>=times[step]){
            ++step;frame=uiPlacementFrame;rows=0;
        }
        if(frame==uiPlacementFrame && rows<32) {
            Microsoft::WRL::ComPtr<ID3D11Buffer> vb,ib;
            UINT stride=0,offset=0,io=0;DXGI_FORMAT fmt{};
            context->IAGetVertexBuffers(0,1,&vb,&stride,&offset);
            if(vb && stride>=20 && stride<=64) {
                Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rt;
                context->OMGetRenderTargets(1,&rt,nullptr);
                D3D11_RENDER_TARGET_VIEW_DESC desc{};
                if(rt)rt->GetDesc(&desc);
                context->IAGetIndexBuffer(&ib,&fmt,&io);
                if(ib && (desc.Format==DXGI_FORMAT_R10G10B10A2_UNORM || desc.Format==DXGI_FORMAT_R11G11B10_FLOAT)){
                    D3D11_BUFFER_DESC v{},b{};vb->GetDesc(&v);ib->GetDesc(&b);
                    ++rows;
                    Logging::Log(std::format("[AbilityMesh] sample={} profile={} draw={},{},{},{},{},{},{}",
                        step,boreProfile.load(),count,start,stride,offset,v.ByteWidth,b.ByteWidth,int(desc.Format)));
                }
            }
        }
    }
    const bool nativeSquare=!tracked && !Runtime::desktopAuditOnly && squareBackbuffer &&
                            (WeaponProbe::requested || PairCapture::weaponTrim.load()>0) && Runtime::enabled;
    if(context==D3DService::pContext && (kind==1 || kind==2) && instances==1 && !base && !first) {
#ifdef BF2VR_DIAGNOSTICS
        if(Runtime::desktopAuditOnly && count==17346 && start==11736 && OpenGlove::mode &&
           WeaponProbe::MatchesLayout(context,52,DXGI_FORMAT_R10G10B10A2_UNORM))
            {OpenGlove::Run(D3DService::pDevice,context,original);return;}
#endif
        const unsigned section=Runtime::desktopAuditOnly?WeaponProbe::armSelection.load():0;
        const bool hide=tracked || (Runtime::desktopAuditOnly && (section || WeaponProbe::hideArms));
        // Map-specific Rebel uniforms can use a different sleeve section.
        // Inspect only standalone skinned buffers once and retain the local
        // camera check in Run so third-person draws are left alone.
        if(tracked && !start && count>=4000 && count<=42000 && !WeaponProbe::ArmStride(count) &&
           !WeaponProbe::Weapon(count,start)) {
            using Microsoft::WRL::ComPtr;
            ComPtr<ID3D11Buffer> vb;
            UINT stride=0,vo=0;
            context->IAGetVertexBuffers(0,1,&vb,&stride,&vo);
            if(vb && !vo && (stride==40 || stride==44 || stride==52 || stride==56 || stride==64)) {
                D3D11_BUFFER_DESC desc{};vb->GetDesc(&desc);
                if(desc.ByteWidth>=stride*300 && desc.ByteWidth<=stride*count &&
                   WeaponProbe::MatchesLayout(context,stride,DXGI_FORMAT_R10G10B10A2_UNORM)) {
                    struct Mesh { ComPtr<ID3D11Buffer> vb; bool sleeve; };
                    static std::vector<Mesh> seen;
                    static uint64_t sampled=~0ull;
                    auto it=std::find_if(seen.begin(),seen.end(),[&](const Mesh& m){return m.vb.Get()==vb.Get();});
                    if(it==seen.end() && sampled!=uiPlacementFrame) {
                        ComPtr<ID3D11ShaderResourceView> palette;
                        context->VSGetShaderResources(2,1,&palette);
                        D3D11_SHADER_RESOURCE_VIEW_DESC pd{};
                        if(palette)palette->GetDesc(&pd);
                        if(pd.ViewDimension==D3D11_SRV_DIMENSION_BUFFER && pd.Format==DXGI_FORMAT_UNKNOWN &&
                           pd.Buffer.NumElements>=336) {
                            sampled=uiPlacementFrame;
                            std::vector<unsigned char> data;
                            const bool sleeve=SUCCEEDED(MarkerGeometryAudit::ReadBuffer(D3DService::pDevice,context,vb.Get(),data)) &&
                                WeaponProbe::SleeveBounds(data,stride);
                            if(seen.size()>=96)seen.erase(seen.begin());
                            seen.push_back({vb,sleeve});
                            it=seen.end()-1;
                            Logging::Log(std::format("[Uniform] count={} stride={} sleeve={}",count,stride,sleeve));
                        }
                    }
                    if(it!=seen.end() && it->sleeve){weaponProbe.Run(original,true);return;}
                }
            }
        }
        if((hide || nativeSquare) && WeaponProbe::MatchesLayout(context,
                WeaponProbe::ArmStride(count,start),DXGI_FORMAT_R10G10B10A2_UNORM)) {
            // Sleeve-only sections must never enter the palm classifier.
            if(tracked && (count==14736 || count==8622 || count==36504 || count==9741 || count==10716)){weaponProbe.Run(original,true);return;}
            const bool droid=count==25854;
            const bool rigidPlate=count==14502;
            const bool officer=count==27246 || count==12072;
            const bool wristPair=droid || rigidPlate || count==18168 || officer;
            const bool separate=count==12312 || count==27246;
            const bool imperial=count==17346 && start==11736;
            if((section && imperial) || (tracked && (leftFocal>0 || rightFocal>0 || ActionsService::handValid[1]))) {
                struct Entry {
                    Microsoft::WRL::ComPtr<ID3D11Buffer> cached,grouped,vertices;
                    UINT offset{},vo{},split{},total{};
                };
                static std::unordered_map<unsigned,std::array<Entry,2>> sections;
                Microsoft::WRL::ComPtr<ID3D11Buffer> ib;
                DXGI_FORMAT format{};UINT offset=0;
                context->IAGetIndexBuffer(&ib,&format,&offset);
                if(ib && format==DXGI_FORMAT_R16_UINT && !(offset%2)) {
                    Microsoft::WRL::ComPtr<ID3D11Buffer> vb;
                    UINT stride=0,vo=0;
                    context->IAGetVertexBuffers(0,1,&vb,&stride,&vo);
                    // Alternate buffers can share a draw count within the same stereo frame.
                    auto& cache=sections[count];
                    auto matches=[&](const Entry& e){return ib.Get()==e.cached.Get() && offset==e.offset &&
                        vb.Get()==e.vertices.Get() && vo==e.vo;};
                    if(!matches(cache[0]))std::swap(cache[0],cache[1]);
                    auto& entry=cache[0];
                    auto& grouped=entry.grouped;
                    auto& split=entry.split;
                    auto& total=entry.total;
                    if(!matches(entry)) {
                        entry.cached=ib;entry.offset=offset;entry.vertices=vb;entry.vo=vo;split=total=0;grouped.Reset();
                        std::vector<unsigned char> bytes;
                        unsigned components=0;
                        const auto hr=MarkerGeometryAudit::ReadBuffer(D3DService::pDevice,context,ib.Get(),bytes);
                        if(SUCCEEDED(hr) && bytes.size()>=size_t(offset)+2ull*(start+count)) {
                            std::vector<unsigned short> indices(count);
                            memcpy(indices.data(),bytes.data()+offset+2*start,2*count);
                            std::vector<Vec4> positions;
                            if(stride>=8 && SUCCEEDED(MarkerGeometryAudit::ReadBuffer(D3DService::pDevice,context,vb.Get(),bytes))){
                                if(droid) {
                                    split=WeaponProbe::SplitDroid(indices,bytes,vo);
                                } else if(rigidPlate || separate) {
                                    split=WeaponProbe::SplitWristSection(indices,bytes,vo,stride);
                                } else {
                                positions.resize(size_t(*std::max_element(indices.begin(),indices.end()))+1);
                                for(auto id:indices){
                                    const size_t pos=vo+size_t(id)*stride;
                                    if(pos+8>bytes.size()){positions.clear();break;}
                                    unsigned short packed[4];memcpy(packed,bytes.data()+pos,8);
                                    using DirectX::PackedVector::XMConvertHalfToFloat;
                                    auto& v=positions[id];
                                    v={XMConvertHalfToFloat(packed[0]),XMConvertHalfToFloat(packed[1]),XMConvertHalfToFloat(packed[2]),1};
                                    if(!(fabs(v.x)<4 && fabs(v.y)<4 && fabs(v.z)<4)){positions.clear();break;}
                                }
                            }
                            }
                            unsigned moved=0;
                            if(!droid && !rigidPlate && !separate)split=imperial?WeaponProbe::GroupHands(indices,components,&positions,&moved):
                                WeaponProbe::SplitPalms(indices,positions);
                            total=static_cast<UINT>(indices.size());
                            if(imperial && split!=8673)split=0;
                            Logging::Log(std::format("[HANDS] position slots={} reassigned pieces={}",positions.size(),moved));
                            if(split){
                                D3D11_BUFFER_DESC desc{};desc.ByteWidth=2*total;
                                desc.Usage=D3D11_USAGE_IMMUTABLE;desc.BindFlags=D3D11_BIND_INDEX_BUFFER;
                                D3D11_SUBRESOURCE_DATA data{indices.data(),0,0};
                                if(FAILED(D3DService::pDevice->CreateBuffer(&desc,&data,&grouped)))split=0;
                            }
                        }
                        Logging::Log(std::format("[HANDS] mesh={} stride={} read={} left={} right={}",count,stride,hr,split,split?total-split:0));
                    }
                    if(!grouped || !split){if(tracked)weaponProbe.Run(original,true);else original();return;}
                    if(tracked)gloveUntil=GetTickCount64()+150;
                    auto drawRange=[&](UINT n,UINT at){
                        if(kind==2)context->DrawIndexedInstanced(n,1,at,0,0);
                        else context->DrawIndexed(n,at,0);
                    };
                    context->IASetIndexBuffer(grouped.Get(),format,0);
                    if(tracked) {
                        // Measure the posed palm and draw with the same private palette.
                        const auto& squeeze=ActionsService::gripValue[0];
                        if(leftFocal<=0)weaponProbe.Run([&]{drawRange(split,0);},true);
                        else if(weaponMotion.support.held)weaponProbe.SupportHand([&]{drawRange(split,0);},droid);
                        else OpenGlove::Run(D3DService::pDevice,context,[&]{
                            if(wristPair)weaponProbe.TrackWrist([&]{drawRange(split,0);},leftMotion,leftFocal,false,officer,droid);
                            else weaponProbe.TrackPalm([&]{drawRange(split,0);},leftMotion,leftFocal,split);
                        },squeeze.isActive?squeeze.currentState:0.f,false,droid);
                        auto rightDraw=[&]{drawRange(total-split,split);};
                        if(rightFocal<=0)weaponProbe.Run(rightDraw,true);
                        else if(!weaponProbe.stowed)weaponProbe.EquippedHand(rightDraw,droid);
                        else {
                            const auto& pressure=ActionsService::gripValue[1];
                            OpenGlove::Run(D3DService::pDevice,context,[&]{
                                if(wristPair)weaponProbe.TrackWrist(rightDraw,rightMotion,rightFocal,true,false,droid);
                                else weaponProbe.TrackPalm(rightDraw,rightMotion,rightFocal,total-split);
                            },pressure.isActive?pressure.currentState:0.f,true,droid);
                        }
                    } else {
                        const float phase=float(GetTickCount64()%4000)*.00157079633f;
                        const float reach=.5f-.5f*std::cos(phase);
                        weaponProbe.PreviewLeft([&]{drawRange(split,0);},-.11f*reach,.06f*reach);
                        drawRange(total-split,split);
                    }
                    context->IASetIndexBuffer(ib.Get(),format,offset);
                    return;
                }
            }
            if(section && (count==11736 && !start)) {weaponProbe.Run(original,true);return;}
            if(section){original();return;}
            if(hide)weaponProbe.Run(original,true);
            else weaponProbe.NativeSquare(original,true);
            return;
        }
        if(nativeSquare) {
            const auto* part=WeaponProbe::Weapon(count,start);
            if(WeaponProbe::CapturedSection(context,count,start) ||
               (part && WeaponProbe::MatchesLayout(context,part->stride,part->format)) ||
               WeaponProbe::MatchesAttachment(context,count,start) ||
               (count==960 && !start && WeaponProbe::MatchesLayout(context,44,DXGI_FORMAT_R10G10B10A2_UNORM))) {
                weaponProbe.NativeSquare(original);
                return;
            }
        }
    }
    unsigned barrel=0;
    if(count==960 && context==D3DService::pContext && (kind==1 || kind==2) &&
       instances==1 && !base && !first && WeaponProbe::tracking &&
       WeaponProbe::HeavyShroud(count,start,GripProfiles::active) &&
       WeaponProbe::MatchesLayout(context,44,DXGI_FORMAT_R10G10B10A2_UNORM)) {
#ifdef BF2VR_DIAGNOSTICS
        WeaponProbe::barrelSeen.fetch_or(16);
        if((WeaponProbe::barrelMask.load() & 16) && GetTickCount64()<WeaponProbe::barrelUntil.load())return;
#endif
        weaponProbe.Run(original,false,(weaponMotion.pairMode&WeaponMotion::ModelGrip)!=0,16);
        return;
    }
    if((count==1152 || count==672) && context==D3DService::pContext &&
       (kind==1 || kind==2) && instances==1 && !base && !first && WeaponProbe::tracking &&
       GripProfiles::active==GripProfiles::Find(37932)) {
        barrel=WeaponProbe::Barrel(count,start);
        if(barrel && WeaponProbe::MatchesAttachment(context,count,start)) {
#ifdef BF2VR_DIAGNOSTICS
            WeaponProbe::barrelSeen.fetch_or(barrel);
            if((WeaponProbe::barrelMask.load() & barrel) && GetTickCount64()<WeaponProbe::barrelUntil.load())return;
#endif
        } else barrel=0;
    }
    if((preview || WeaponProbe::tracking) && context==D3DService::pContext &&
       (kind==1 || kind==2) && instances==1 && !base && !first) {
        if(const auto* section=WeaponProbe::CapturedSection(context,count,start)) {
            const bool model=!preview && (weaponMotion.pairMode&WeaponMotion::ModelGrip);
            if(model && section->primary)weaponProbe.Observe(section->primary);
            if(model)barrelSurvey.Sample(context,section->primary?section->primary:boreProfile.load(),count,start);
            weaponProbe.Run(original,false,model,barrel);
            return;
        }
    }
    if(context==D3DService::pContext && (kind==2 || barrel) && instances==1 && !base && !first) {
#ifdef BF2VR_DIAGNOSTICS
        if(WeaponProbe::tracking && WeaponProbe::SpecialistCheck(context,count,start)) {
            weaponProbe.Run(original,true);
            return;
        }
#endif
        if(Runtime::desktopAuditOnly ? preview : WeaponProbe::tracking) {
            const auto* part=WeaponProbe::Weapon(count,start);
            if((part && WeaponProbe::MatchesLayout(context,part->stride,part->format)) ||
               WeaponProbe::MatchesAttachment(context,count,start)) {
                const bool model=!Runtime::desktopAuditOnly && (weaponMotion.pairMode&WeaponMotion::ModelGrip);
                if(model)weaponProbe.Observe(count);
                weaponProbe.Run(original,false,model,barrel);
                return;
            }
        }
    }
    if((preview || (WeaponProbe::tracking && (weaponMotion.pairMode&WeaponMotion::ModelGrip))) &&
       context==D3DService::pContext &&
       (kind==1 || kind==2) && instances==1 && !base && !first && count>=12 &&
       weaponProbe.TryExtra(original,preview))return;

    RecordDraw(context,kind,count,instances);
    ExecuteAnchoredUiDraw(context,kind,start,base,[&]{ExecuteHudDraw(context,[&]{
        original();

        if(context==D3DService::pContext && count==3 && instances==1 &&
           NativeEye::highRes && NativeEye::request.load()>0)
            NativeEye::composite.Replay(context,uiPlacementFrame,OpenXRService::RenderEye(),original);
    });});
}
void DeferredDraw(ID3D11DeviceContext* ctx,UINT count,UINT start) {
    DispatchUiDraw(ctx,0,count,1,start,0,0,[&]{deferredDrawHook.unsafe_call<void>(ctx,count,start);});
}
void DeferredIndexed(ID3D11DeviceContext* ctx,UINT count,UINT start,INT base) {
    DispatchUiDraw(ctx,1,count,1,start,base,0,[&]{deferredIndexedHook.unsafe_call<void>(ctx,count,start,base);});
}
void DeferredIndexedInstanced(ID3D11DeviceContext* ctx,UINT count,UINT instances,UINT start,INT base,UINT first) {
    DispatchUiDraw(ctx,2,count,instances,start,base,first,[&]{deferredIndexedInstancedHook.unsafe_call<void>(ctx,count,instances,start,base,first);});
}
void DeferredInstanced(ID3D11DeviceContext* ctx,UINT count,UINT instances,UINT start,UINT first) {
    DispatchUiDraw(ctx,3,count,instances,start,0,first,[&]{deferredInstancedHook.unsafe_call<void>(ctx,count,instances,start,first);});
}
void DeferredResources(ID3D11DeviceContext* ctx,UINT first,UINT count,ID3D11ShaderResourceView* const* views) {
    TrackHudResources(ctx,first,count,views);deferredResourcesHook.unsafe_call<void>(ctx,first,count,views);
}
#ifdef BF2VR_DIAGNOSTICS
std::vector<DrawSnapshot> auditRows;
#endif
std::vector<Microsoft::WRL::ComPtr<ID3D11RenderTargetView>> auditSurfaces;
#ifdef BF2VR_DIAGNOSTICS
void SaveAuditSurfaces() {
    if(auditSurfaces.empty())return;
    FrameBlitter convert;
    if(FAILED(convert.Initialize(D3DService::pDevice,D3DService::pContext))) { Logging::Log("[HUD_AUDIT] Surface converter unavailable");return; }
    const auto folder=auditFile.parent_path()/auditFile.stem();
    std::filesystem::create_directories(folder);
    std::ofstream notes(folder/"surfaces.csv");notes << "index,rtv,format,width,height,result\n";
    for(size_t i=0;i<auditSurfaces.size();++i) {
        auto* target=auditSurfaces[i].Get();
        Microsoft::WRL::ComPtr<ID3D11Resource> resource;target->GetResource(&resource);
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        if(FAILED(resource.As(&texture)))continue;
        D3D11_TEXTURE2D_DESC desc{};texture->GetDesc(&desc);
        D3D11_RENDER_TARGET_VIEW_DESC view{};target->GetDesc(&view);
        // Convert diagnostic HDR/typeless surfaces to a readable RGBA8 preview.
        // This clips out-of-range colours; it is not a compositing reference.
        D3D11_TEXTURE2D_DESC outputDesc{};outputDesc.Width=desc.Width;outputDesc.Height=desc.Height;
        outputDesc.MipLevels=outputDesc.ArraySize=1;outputDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        outputDesc.SampleDesc.Count=1;outputDesc.BindFlags=D3D11_BIND_RENDER_TARGET;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> output;Microsoft::WRL::ComPtr<ID3D11RenderTargetView> outputTarget;
        HRESULT result=D3DService::pDevice->CreateTexture2D(&outputDesc,nullptr,&output);
        if(SUCCEEDED(result))result=D3DService::pDevice->CreateRenderTargetView(output.Get(),nullptr,&outputTarget);
        if(SUCCEEDED(result))result=convert.Copy(texture.Get(),view.Format,outputTarget.Get(),desc.Width,desc.Height);
        EyePixels pixels;
        if(SUCCEEDED(result))result=ReadEyePixels(D3DService::pDevice,D3DService::pContext,outputTarget.Get(),pixels);
        if(SUCCEEDED(result)) {
            std::ofstream file(folder/("surface-"+std::to_string(i)+".ppm"),std::ios::binary);
            file << "P6\n" << pixels.width << " " << pixels.height << "\n255\n";
            file.write(reinterpret_cast<const char*>(pixels.rgb.data()),static_cast<std::streamsize>(pixels.rgb.size()));
            if(!file)result=E_FAIL;
            std::ofstream alpha(folder/("surface-"+std::to_string(i)+"-alpha.pgm"),std::ios::binary);
            alpha << "P5\n" << pixels.width << " " << pixels.height << "\n255\n";
            alpha.write(reinterpret_cast<const char*>(pixels.alpha.data()),static_cast<std::streamsize>(pixels.alpha.size()));
            if(!alpha)result=E_FAIL;
        }
        notes << std::format("{},{},{},{},{},{}\n",i,reinterpret_cast<uintptr_t>(target),static_cast<int>(view.Format),desc.Width,desc.Height,static_cast<int>(result));
    }
    Logging::Log("[HUD_AUDIT] Candidate surfaces saved to "+folder.string()+"; colour-clipped previews, not final HUD classification");
}
#endif
std::vector<unsigned> hudEvidence;
void RecordDraw(ID3D11DeviceContext* context,unsigned kind,unsigned count,unsigned instances) {
    if(insideHudTransform || !auditActive || context!=D3DService::pContext)return;
    std::lock_guard lock(Runtime::mutex);
    // Automatic discovery must see late HUD draws even on busy maps.
    // Keep the limits on manual diagnostic captures only.
    if(Runtime::enabled && auditActive && startupSelection) {
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target;
        context->OMGetRenderTargets(1,&target,nullptr);
        if(!target)return;
        D3D11_RENDER_TARGET_VIEW_DESC view{};target->GetDesc(&view);
        if(view.Format!=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB)return;
        const auto row=SnapshotDraw(context,kind,count,instances);
        if(row.depth || !row.blend || row.width<640 || row.height<480)return;
        size_t index=0;
        while(index<auditSurfaces.size() && auditSurfaces[index].Get()!=target.Get())++index;
        if(index==auditSurfaces.size()){auditSurfaces.push_back(target);hudEvidence.resize(index+1);}
        if(hudEvidence[index]==3)return;
        Microsoft::WRL::ComPtr<ID3D11DeviceContext1> ctx;
        if(FAILED(context->QueryInterface(IID_PPV_ARGS(&ctx))))return;
        UINT counts[3]{},strides[3]{};
        ID3D11Buffer* buffers[3]{};UINT offsets[3]{};
        ctx->VSGetConstantBuffers1(0,3,buffers,offsets,counts);
        for(auto* buffer:buffers)if(buffer)buffer->Release();
        ctx->IAGetVertexBuffers(0,3,buffers,strides,offsets);
        for(auto* buffer:buffers)if(buffer)buffer->Release();
        const bool world=UiAnchorTransform::WorldLayer(counts[1],counts[2],strides[1],strides[2]);
        if(world)hudEvidence[index]|=1;
        if(UiAnchorTransform::AimLayer(world,counts[0],strides[0]))hudEvidence[index]|=2;
        return;
    }
    if(Runtime::enabled && auditActive && auditDrawCount<8192) {
        ++auditDrawCount;
        const auto row=SnapshotDraw(context,kind,count,instances);
#ifdef BF2VR_DIAGNOSTICS
        auditRows.push_back(row);
#endif
#ifdef BF2VR_DIAGNOSTICS
        if(Runtime::desktopAuditOnly)MarkerCameraAudit::Draw(context,row.width,row.height,row.depth,row.blend);
#endif
        if(!row.depth && row.blend && row.width>=640 && row.height>=480 && auditSurfaces.size()<8) {
            Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target;context->OMGetRenderTargets(1,&target,nullptr);
            bool seen=false;for(const auto& saved:auditSurfaces)seen |= saved.Get()==target.Get();
            if(target && !seen)auditSurfaces.push_back(target);
        }
    }
}
void FinishDrawAudit() {
    if(!auditActive.exchange(false))return;
    if(startupSelection) {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> backbuffer;
        D3D11_TEXTURE2D_DESC screen{};
        if(D3DService::pSwapChain && SUCCEEDED(D3DService::pSwapChain->GetBuffer(0,IID_PPV_ARGS(&backbuffer))))backbuffer->GetDesc(&screen);
        int last=-1,lastComplete=-1;unsigned matches=0,complete=0;
        for(size_t i=0;i<auditSurfaces.size();++i) {
            Microsoft::WRL::ComPtr<ID3D11Resource> resource;auditSurfaces[i]->GetResource(&resource);
            Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;D3D11_TEXTURE2D_DESC desc{};
            D3D11_RENDER_TARGET_VIEW_DESC view{};auditSurfaces[i]->GetDesc(&view);
            if(SUCCEEDED(resource.As(&texture)))texture->GetDesc(&desc);
            if(HudStartupSelection::Matches(static_cast<unsigned>(view.Format),desc.Width,desc.Height,screen.Width,screen.Height)) {
                ++matches;last=static_cast<int>(i);
                if(hudEvidence[i]==3){++complete;lastComplete=last;}
            }
        }
        const int selected=HudStartupSelection::Choose(matches,complete,last,lastComplete);
        const uintptr_t key=selected>=0 ? reinterpret_cast<uintptr_t>(auditSurfaces[selected].Get()) : 0;
        if(startupConfirmation.Confirm(key)) {
            if(auditSurfaces[selected].Get()!=selectedHudTarget.Get()) {
                selectableSurfaces=auditSurfaces;D3DService::SelectHudSurface(selected);
            }
            startupSelection=false;
            nextHudDiscovery=uiPlacementFrame+30;
            Logging::Log("[HUD_STARTUP] UI target confirmed across three frames; automatic HUD/menu preset ready, no image readback");
        } else if(++startupFrames>=8) {
            startupSelection=false;
            nextHudDiscovery=uiPlacementFrame+30;
            Logging::Log(std::format("[HUD_STARTUP] Pending confirmation: candidates={} full={} both_layouts={} size={}x{}",auditSurfaces.size(),matches,complete,screen.Width,screen.Height));
        } else auditPending=true;
        auditSurfaces.clear();return;
    }
#ifdef BF2VR_DIAGNOSTICS
    try {
        std::ofstream file(auditFile);
        file << "order,kind,count,instances,ps,vs,rtv,width,height,depth,blend,vx,vy,vw,vh\n";
        for(size_t i=0;i<auditRows.size();++i) { const auto& r=auditRows[i];
            file << std::format("{},{},{},{},{},{},{},{},{},{},{},{},{},{},{}\n",i,r.kind,r.count,r.instances,r.pixel,r.vertex,r.target,r.width,r.height,r.depth,r.blend,r.viewport.TopLeftX,r.viewport.TopLeftY,r.viewport.Width,r.viewport.Height); }
        if(!file)throw std::runtime_error("audit write failed");
        if(Runtime::desktopAuditOnly && !MarkerCameraAudit::Active() && !Runtime::hudAnchorsEnabled)SaveAuditSurfaces();
        else {
            const auto folder=auditFile.parent_path()/auditFile.stem();std::filesystem::create_directories(folder);
            std::ofstream notes(folder/"surfaces.csv");notes << "index,rtv,format,width,height,result\n";
            for(size_t i=0;i<auditSurfaces.size();++i) {
                auto* target=auditSurfaces[i].Get();Microsoft::WRL::ComPtr<ID3D11Resource> resource;target->GetResource(&resource);
                Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;D3D11_TEXTURE2D_DESC desc{};D3D11_RENDER_TARGET_VIEW_DESC view{};target->GetDesc(&view);
                if(SUCCEEDED(resource.As(&texture)))texture->GetDesc(&desc);
                notes << std::format("{},{},{},{},{},metadata_only\n",i,reinterpret_cast<uintptr_t>(target),static_cast<int>(view.Format),desc.Width,desc.Height);
            }
            Logging::Log("[HUD_AUDIT] Metadata only; no GPU readback or image export performed");
        }
        selectableSurfaces=auditSurfaces;
        Logging::Log(std::format("[HUD_AUDIT] Saved {} draw records (limit8192), methods mask={}, file={}; ignore capture timing",auditRows.size(),auditMethods,auditFile.string()));
    } catch(const std::exception& e) { Logging::Log(std::string("[HUD_AUDIT] Failed: ")+e.what()); }
#endif
    auditSurfaces.clear();
}
#ifdef BF2VR_DIAGNOSTICS
unsigned captureMask=0;
#endif
void* ResolveLocalJumpStub(void* target) {
    HMODULE originalModule = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(target), &originalModule)) return nullptr;
    void* visited[8]{};
    void* current = target;
    for (size_t depth = 0; depth < 8; ++depth) {
        if (!IsReadable(current, 5)) return nullptr;
        auto* bytes = reinterpret_cast<const unsigned char*>(current);
        if (bytes[0] != 0xE9) return current != target ? current : nullptr;
        for (size_t i = 0; i < depth; ++i) if (visited[i] == current) return nullptr;
        visited[depth] = current;
        int32_t displacement = 0;
        memcpy(&displacement, bytes + 1, sizeof(displacement));
        auto address = static_cast<int64_t>(reinterpret_cast<uintptr_t>(current)) + 5 + displacement;
        if (address <= 0) return nullptr;
        void* next = reinterpret_cast<void*>(static_cast<uintptr_t>(address));
        HMODULE nextModule = nullptr;
        MEMORY_BASIC_INFORMATION info{};
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(next), &nextModule) || nextModule != originalModule ||
            !VirtualQuery(next, &info, sizeof(info)) || info.State != MEM_COMMIT ||
            (info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) ||
            !(info.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return nullptr;
        Logging::Log(std::format("[D3D11] Native E9 stub: 0x{:X} -> 0x{:X}",
            reinterpret_cast<uintptr_t>(current), reinterpret_cast<uintptr_t>(next)));
        current = next;
    }
    return nullptr; // reject cycles and unexpectedly long chains
}
const char* HookErrorName(safetyhook::InlineHook::Error error) {
    using E = safetyhook::InlineHook::Error;
    switch (error.type) {
    case E::BAD_ALLOCATION: return "BAD_ALLOCATION";
    case E::FAILED_TO_DECODE_INSTRUCTION: return "FAILED_TO_DECODE_INSTRUCTION";
    case E::SHORT_JUMP_IN_TRAMPOLINE: return "SHORT_JUMP_IN_TRAMPOLINE";
    case E::IP_RELATIVE_INSTRUCTION_OUT_OF_RANGE: return "IP_RELATIVE_INSTRUCTION_OUT_OF_RANGE";
    case E::UNSUPPORTED_INSTRUCTION_IN_TRAMPOLINE: return "UNSUPPORTED_INSTRUCTION_IN_TRAMPOLINE";
    case E::FAILED_TO_UNPROTECT: return "FAILED_TO_UNPROTECT";
    case E::NOT_ENOUGH_SPACE: return "NOT_ENOUGH_SPACE";
    default: return "UNKNOWN";
    }
}
bool InstallGraphicsHook(SafetyHookInline& destination, void* target, void* callback, const char* name) {
    HMODULE module = nullptr;
    char path[32768]{};
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(target), &module);
    if (module) GetModuleFileNameA(module, path, sizeof(path));
    Logging::Log(std::format("[D3D11] {} target=0x{:X} module={} offset=0x{:X}", name,
        reinterpret_cast<uintptr_t>(target), path, reinterpret_cast<uintptr_t>(target) - reinterpret_cast<uintptr_t>(module)));
    if (IsReadable(target, 24)) {
        std::string bytes;
        for (size_t i = 0; i < 24; ++i) bytes += std::format("{:02X} ", reinterpret_cast<const unsigned char*>(target)[i]);
        Logging::Log(std::string("[D3D11] Target bytes: ") + bytes);
    }
    // Keep the structured error, which the easy API otherwise discards.
    auto result = safetyhook::InlineHook::create(target, callback, safetyhook::InlineHook::StartDisabled);
    if (!result && result.error().type == safetyhook::InlineHook::Error::IP_RELATIVE_INSTRUCTION_OUT_OF_RANGE) {
        if (void* implementation = ResolveLocalJumpStub(target)) {
            Logging::Log(std::string("[D3D11] ") + name + " relocation failed at entry stub; trying native implementation");
            result = safetyhook::InlineHook::create(implementation, callback, safetyhook::InlineHook::StartDisabled);
        }
    }
    if (!result) {
        const auto error = result.error();
        Logging::Log(std::string("[D3D11] ") + name + " hook failed: " + HookErrorName(error), static_cast<int>(error.type));
        return false;
    }
    destination = std::move(*result);
    if (auto enabled = destination.enable(); !enabled) {
        Logging::Log(std::string("[D3D11] ") + name + " enable failed: " + HookErrorName(enabled.error()));
        return false;
    }
    Logging::Log(std::string("[D3D11] ") + name + " hook installed");
    return true;
}
}
void D3DService::ConfigureStartupHud(const std::string& shader) {
    pendingHudShader=shader;
    EnableHudTransform(true);
    if(auditMethods==15 && hudHookReady) {
        autoHudDiscovery=!Runtime::desktopAuditOnly;
        startupSelection=true;startupFrames=0;startupConfirmation={};auditPending=true;
        Logging::Log("[HUD_STARTUP] Automatic HUD/menu preset; discovering current UI target");
    } else Logging::Log("[HUD_STARTUP] Required draw hooks unavailable; native UI retained");
}
void D3DService::SelectHudSurface(int index) {
    MenuInput::SetVisualActive(false);
    hudSlots.fill(false);hudMayBeBound=false;
    selectedHudTargetKey=nullptr;selectedHudTarget.Reset();
    pairHud.Reset();pairHudFrame=~0ull;
    hudOverlayTarget.Reset();hudOverlayView.Reset();hudOverlayFrame=~0ull;
    selectedHudView.Reset();selectedHudResource.Reset();
    knownHudSlot=D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT;
    lastHudProducer=lastHudBinding=uiPlacementFrame;
    uiAnchorFailed=false;
    if(index<0 || static_cast<size_t>(index)>=selectableSurfaces.size()) {
        Logging::Log("[HUD_TRANSFORM] No valid selected surface; native HUD retained");return;
    }
    selectedHudTarget=selectableSurfaces[index];selectedHudTargetKey=selectedHudTarget.Get();
    selectableSurfaces[index]->GetResource(&selectedHudResource);
    if(!Runtime::desktopAuditOnly)selectableSurfaces.clear();
    Logging::Log(std::format("[HUD_TRANSFORM] Selected audit surface {}; resource=0x{:X}",index,reinterpret_cast<uintptr_t>(selectedHudResource.Get())));
}
void D3DService::QueueHudShader(const std::string& code) { pendingHudShader=code; }
void D3DService::EnableHudTransform(bool enable) {
    if(enable && !hudHookReady) { Logging::Log("[HUD_TRANSFORM] Resource hook unavailable; native HUD retained");return; }
    if(!enable)MenuInput::SetVisualActive(false);
    if(hudEnabled.exchange(enable)!=enable)Logging::Log(enable ? "[HUD_TRANSFORM] Enabled for selected texture; no CPU readback" : "[HUD_TRANSFORM] Disabled; native bindings retained");
}
#ifdef BF2VR_DIAGNOSTICS
void D3DService::RequestHudPreview(const std::filesystem::path& file) {
    if(Runtime::desktopAuditOnly)hudPreviewFile=file;
}
#endif
namespace {
void TrackHudResources(ID3D11DeviceContext* context,UINT first,UINT count,ID3D11ShaderResourceView* const* views) {
#ifdef BF2VR_DIAGNOSTICS
    if(context!=D3DService::pContext)FlashTrace::Bind(context,first,count,views);
#endif
    if(!insideHudTransform && context==D3DService::pContext && Runtime::enabled && hudEnabled && views &&
       first<D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT && count<=D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT-first) {
        std::lock_guard lock(Runtime::mutex);
        if(!Runtime::enabled)return;
        for(UINT i=0;i<count;++i) {
            bool match=false;
            if(views[i] && selectedHudResource) {
                match=views[i]==selectedHudView.Get();
                // The engine can recreate the SRV while keeping the same texture.
                if(!match && (!selectedHudView || first+i==knownHudSlot)) {
                    Microsoft::WRL::ComPtr<ID3D11Resource> resource;views[i]->GetResource(&resource);
                    match=resource.Get()==selectedHudResource.Get();
                    if(match) {
                        selectedHudView=views[i];knownHudSlot=first+i;
                        Logging::Log(std::format("[HUD_TRANSFORM] Native HUD binding identified at slot {}; processing deferred until draw",first+i));
                    }
                }
                if(match)lastHudBinding=uiPlacementFrame;
            }
            hudSlots[first+i]=match;
        }
        hudMayBeBound=std::any_of(hudSlots.begin(),hudSlots.end(),[](bool x){return x;});
    }
}
}
void D3DService::ResourcesDetour(ID3D11DeviceContext* context,UINT first,UINT count,ID3D11ShaderResourceView* const* views) {
    TrackHudResources(context,first,count,views);
    resourcesHook.unsafe_call<void>(context,first,count,views);
}
void D3DService::DrawDetour(ID3D11DeviceContext* context,UINT count,UINT start) {
    DispatchUiDraw(context,0,count,1,start,0,0,[&]{drawHook.unsafe_call<void>(context,count,start);});
}
void D3DService::IndexedDetour(ID3D11DeviceContext* context,UINT count,UINT start,INT base) {
    DispatchUiDraw(context,1,count,1,start,base,0,[&]{indexedHook.unsafe_call<void>(context,count,start,base);});
}
void D3DService::IndexedInstancedDetour(ID3D11DeviceContext* context,UINT count,UINT instances,UINT start,INT base,UINT first) {
    DispatchUiDraw(context,2,count,instances,start,base,first,[&]{indexedInstancedHook.unsafe_call<void>(context,count,instances,start,base,first);});
}
void D3DService::InstancedDetour(ID3D11DeviceContext* context,UINT count,UINT instances,UINT start,UINT first) {
    DispatchUiDraw(context,3,count,instances,start,0,first,[&]{instancedHook.unsafe_call<void>(context,count,instances,start,first);});
}
#ifdef BF2VR_DIAGNOSTICS
void D3DService::RequestHudAudit(const std::filesystem::path& file) {
    if(!auditMethods) { Logging::Log("[HUD_AUDIT] No draw audit hooks available");return; }
    if(auditActive || auditPending) { Logging::Log("[HUD_AUDIT] Capture already pending");return; }
    startupSelection=false;
    if(Runtime::desktopAuditOnly)MarkerCameraAudit::RequestDraws();
    auditFile=file;auditPending=true;
    Logging::Log("[HUD_AUDIT] One-frame draw-state audit requested; drawing unchanged");
}
#endif
#ifdef BF2VR_DIAGNOSTICS
void D3DService::RequestEyeTrace(const std::filesystem::path& file) {
    if(eyeTrace.Active() || sourceTrace.Active() || rotatedTrace.Active())return;
    auto sourceFile=file.parent_path()/(L"Source-"+file.filename().wstring());
    if(!eyeTrace.Start(file) || !sourceTrace.Start(sourceFile)) {
        eyeTrace.Stop();sourceTrace.Stop();
        Logging::Log("[EYE_TRACE] Cannot start paired trace");
        return;
    }
    const bool wait=DeleteFileW((file.parent_path()/L"WaitBeforeCopy.flag").c_str())!=FALSE;
    if(!rotation.Start(file.parent_path()/(L"Rotation-"+file.stem().wstring()+L".csv"),wait))
        Logging::Log("[EYE_TRACE] Rotation log unavailable");
    else if(!wait && rotatedTrace.Start(file.parent_path()/(L"Rotated-"+file.filename().wstring())))
        Logging::Log("[EYE_TRACE] Capturing source, eye and post-Present samples");
    else Logging::Log(wait ? "[EYE_TRACE] Paired trace with bounded GPU wait" :
                             "[EYE_TRACE] Paired trace without GPU wait");
}
void D3DService::RequestStereoCapture(const std::filesystem::path& directory) {
    if(!Runtime::desktopAuditOnly) { Logging::Log("[STEREO_CAPTURE] GPU readback disabled in VR");return; }
    captureDirectory=directory; capturePending=true; captureMask=0;
    Logging::Log("[STEREO_CAPTURE] Requested one pair; readback will briefly stall, disregard timing windows");
}
#endif
namespace {
void ApplyQuestLook(HWND window) {
    static QuestMouseLook look;
    static auto previous=Timing::Clock::now();
    const auto now=Timing::Clock::now();
    const float elapsed=std::chrono::duration<float>(now-previous).count();
    previous=now;
    const auto& stick=ActionsService::lookValue;
    CURSORINFO cursor{sizeof(CURSORINFO)};
    const bool focused=window && GetForegroundWindow()==window;
    const bool gameplay=focused && !VrOptions::IsVisible() && GetCursorInfo(&cursor) &&
        !(cursor.flags&CURSOR_SHOWING);
    const bool active=OpenXRService::xrFocused && OpenXRService::poseValid && stick.isActive;
    const auto move=look.Update(active && gameplay,
        stick.currentState.x,stick.currentState.y,elapsed,Runtime::questLookSpeed);
    static bool mouseReported=false;
    if((move.x || move.y) && GetForegroundWindow()==window) {
        INPUT input{};
        input.type=INPUT_MOUSE;
        input.mi.dx=move.x;input.mi.dy=move.y;
        input.mi.dwFlags=MOUSEEVENTF_MOVE;input.mi.dwExtraInfo=MenuInput::questTag;
        const bool sent=SendInput(1,&input,sizeof(input))==1;
        if(!mouseReported) {
            mouseReported=true;
            Logging::Log(sent?"[QUEST_LOOK] OpenXR right stick sent relative look input":
                "[QUEST_LOOK] Windows rejected relative look input");
        }
    }
}
}

HRESULT D3DService::PresentDetour(IDXGISwapChain* swapChain, UINT interval, UINT flags) {
    // Ignore other swapchains: the methods are shared across D3D11 objects.
    if (flags & DXGI_PRESENT_TEST) return presentHook.call<HRESULT>(swapChain, interval, flags);
    // A resize may synchronously need the window thread. Never wait on
    // the VR lock once shutdown has started, even during XR destruction.
    if(!Runtime::enabled) {
        const HRESULT result=presentHook.call<HRESULT>(swapChain,interval,flags);
        if(squareSource.exitSize.load() && swapChain==pSwapChain) {
            DXGI_SWAP_CHAIN_DESC desc{};
            if(SUCCEEDED(swapChain->GetDesc(&desc)))
                squareSource.ObserveExit(desc.BufferDesc.Width,desc.BufferDesc.Height,result,flags);
        }
        return result;
    }
#ifdef BF2VR_DIAGNOSTICS
    RotationTrace::Sample rotationSample{};
    bool gamePresent = false;
    const auto entry = Timing::Clock::now();
#endif
    {
        std::unique_lock lock(Runtime::mutex);
#ifdef BF2VR_DIAGNOSTICS
        const auto lockAcquired = Timing::Clock::now();
#endif
        if (Runtime::enabled && (swapChain == pSwapChain || MatchesGameSwapchain(swapChain, pDevice, gameWindow))) {
#ifdef BF2VR_DIAGNOSTICS
            gamePresent = true;
            if(FlashTrace::frame||FlashTrace::waitFrames){
                FlashTrace::Aim aim{-1};
                float trail[4]{};
                if(barrelValid && barrelRevision==OpenXRService::poseRevision && barrelEye==OpenXRService::RenderEye() &&
                   NearTrail(barrelRay,1.f/std::tan(Runtime::cameraFov.load()*.00872664626f),trail)){
                    const auto& o=barrelRay.origin;
                    aim={int(barrelEye),o.x,o.y,o.z,trail[0],trail[1]};
                    Vec4 tip{},spawn{};
                    bool measured{};
                    const auto basePoint=barrelSurvey.Target(barrelRay,barrelGrip,boreProfile.load(),measured);
                    const auto ahead=WeaponRay{basePoint,barrelRay.direction}.At(.20f);
                    if(BF2Service::FlashTarget(barrelWeapon,basePoint,tip,spawn,&ahead,nullptr,measured)){
                        aim.located=true;
                        memcpy(aim.muzzle,&tip.x,sizeof(aim.muzzle));
                        memcpy(aim.spawn,&spawn.x,sizeof(aim.spawn));
                    }
                }
                if(Runtime::desktopAuditOnly && FlashTrace::frame){
                    Matrix4 model{},socket{};uintptr_t weapon{};
                    if(BF2Service::WeaponPoses(model,socket,weapon) && ValidRigid(socket))
                        aim={2,socket.o.x,socket.o.y,socket.o.z,0,0};
                }
                FlashTrace::Present(pContext,aim);
            }
            if(Runtime::desktopAuditOnly && GetForegroundWindow()==gameWindow && !FlashTrace::frame)
                FlashTrace::VentTick((GetAsyncKeyState('R')&0x8000)!=0,(GetAsyncKeyState(VK_F3)&0x8000)!=0);
#endif
            barrelSurvey.Report();
            barrelSurvey.Poll(pContext);
            weaponProbe.NextFrame();
#ifdef BF2VR_DIAGNOSTICS
            MarkerGeometryAudit::Present(pDevice,pContext);
#endif
            static OpenXRService::StereoPair trial{};
            static unsigned remaining=0,completed=0,lastSerial=0,shown=0;
            static ULONGLONG startPreview=0,visibleStart=0;
            static std::chrono::steady_clock::time_point firstSubmit,lastSubmit;
            static double longestMs=0;
            static unsigned over25=0,over40=0;
            if(!PairCapture::pairedRun)LightingCapture::pair.Present(pContext,PairCapture::trace.age);
            if(PairCapture::weaponTrim.exchange(0)>0) {
                if(!PairCapture::preview)Logging::Log(std::format("[WeaponPair] passes={} draws={},{}",PairCapture::weaponSlot,PairCapture::weaponCalls[0],PairCapture::weaponCalls[1]));
                if(PairCapture::preview && (shown==1 || PairCapture::armPercent!=PairCapture::requestedArmPercent.load())) {
                    Logging::Log(std::format("[PairXR] arm draws={},{} scale={} next={}",PairCapture::armCalls[0],PairCapture::armCalls[1],PairCapture::armPercent,PairCapture::requestedArmPercent.load()));
                }
                PairCapture::armPercent=PairCapture::requestedArmPercent.load();
                PairCapture::armCalls[0]=PairCapture::armCalls[1]=0;
                PairCapture::weaponSlot=PairCapture::weaponCalls[0]=PairCapture::weaponCalls[1]=0;
            }
            if(!PairCapture::pairedRun)PairCapture::trace.Present(pContext);
            static unsigned watchdog=0;
            static ULONGLONG resizeStart=0;
            if(PairCapture::automatic && !Runtime::desktopAuditOnly && !PairCapture::busy &&
               OpenXRService::renderReady && OpenXRService::poseValid && OpenXRService::xrRunning &&
               !OpenXRService::xrExiting) {
                if(!resizeStart)resizeStart=GetTickCount64();
                if(squareBackbuffer && (!squareSource.expected.load() || squareSource.matches>=4)) {
                    if(!PairCapture::busy.exchange(true)) {
                        PairCapture::automatic=false;
                        PairCapture::request=6;
                        Runtime::effects[Runtime::aaRow]=0;
                        Logging::Log("[PairXR] Starting continuous stereo with game AA");
                    }
                } else if(GetTickCount64()-resizeStart>6500) {
                    PairCapture::automatic=false;
                    Logging::Log("[PairXR] Square source unavailable; restoring alternate eyes");
                }
            }
            if(!PairCapture::trace.frame && !PairCapture::trigger && !LightingCapture::ready) {
                if(auto mode=PairCapture::request.exchange(0)) {
                    LightingCapture::pair={};
                    LightingCapture::enabled=true;
                    if(mode==5 || mode==6) {
                        watchdog=0;
                        LightingCapture::exposure={};
                        PairCapture::preview=mode==6;
                        remaining=mode==6?1u:24u;
                        completed=lastSerial=shown=0;
                        startPreview=GetTickCount64();
                        visibleStart=0;longestMs=0;over25=over40=0;
                        PairCapture::pairedRun=true;
                        PairCapture::verified=0;
                    } else {
                        watchdog=240;
                        PairCapture::restart=mode;
                    }
                } else if(watchdog && --watchdog==0 && PairCapture::busy) {
                    LightingCapture::enabled=false;
                    PairCapture::restart=0;
                    PairCapture::busy=false;
                    Logging::Log("[ViewPair] Trial timed out");
                }
            }
            ViewTrace::Present(OpenXRService::RenderEye(),OpenXRService::poseRevision);
            ++uiPlacementFrame;
            for(auto& [ctx,transform]:uiAnchors)if(transform)transform->NextFrame();
            FinishDrawAudit();
#ifdef BF2VR_DIAGNOSTICS
            Timing::Add(Timing::LockWait, static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(lockAcquired-entry).count()));
            static Timing::Clock::time_point previousReturn{};
            if (previousReturn.time_since_epoch().count()) Timing::Add(Timing::GameGap,
                static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(entry-previousReturn).count()));
            previousReturn = entry;
#endif
            if (pSwapChain != swapChain) {
                pSwapChain = swapChain;
                Logging::Log("[D3D11] Actual game DXGI Present callback observed");
            }
            if(!Runtime::desktopAuditOnly) {
            BF2Service::RefreshMainView();
            MenuInput::UpdateQuestPointer();
            ApplyQuestLook(gameWindow);
            OpenXRService::HandleStates();
            if (!OpenXRService::xrExiting) {
                const bool discardTrial=PairCapture::SkipPresent() || PairCapture::pairedRun;
                if (auto* eye = discardTrial ? nullptr : OpenXRService::EyeTarget()) {
#ifdef BF2VR_DIAGNOSTICS
                    if (Runtime::cameraEnabled && Runtime::projectionEnabled) {
                        static uint64_t samples=0, eyeMismatch=0, revisionMismatch=0;
                        ++samples;
                        eyeMismatch += BF2Service::projectionEye != OpenXRService::RenderEye();
                        revisionMismatch += BF2Service::projectionRevision != OpenXRService::poseRevision;
                        static auto auditStart = Timing::Clock::now();
                        if (Timing::Clock::now()-auditStart >= std::chrono::seconds(5)) {
                            Logging::Log(std::format("[EYE_AUDIT] samples={} eye_mismatch={} pose_revision_mismatch={}; CPU hook attribution, not GPU provenance", samples, eyeMismatch, revisionMismatch));
                            samples=eyeMismatch=revisionMismatch=0; auditStart=Timing::Clock::now();
                        }
                    }
                    Timing::Scope captureTiming(Timing::CopyCPU);
#endif
                    Microsoft::WRL::ComPtr<ID3D11Texture2D> backbuffer;
                    DXGI_SWAP_CHAIN_DESC desc{};
                    HRESULT hr = swapChain->GetDesc(&desc);
                    if (SUCCEEDED(hr)) hr = swapChain->GetBuffer(0, IID_PPV_ARGS(&backbuffer));
                    if (SUCCEEDED(hr)) {
                        D3D11_TEXTURE2D_DESC actual{}; backbuffer->GetDesc(&actual);
                        squareBackbuffer=actual.Width==2160 && actual.Height==2160;
                        squareSource.windowed=desc.Windowed!=FALSE;
                        if(squareSource.expected.load()) {
                            auto* current=DXRenderer::getScreen();
                            if(isValidPtr(current)) squareSource.Observe(actual.Width,actual.Height,current->bufferWidth,current->bufferHeight);
                            else squareSource.Observe(actual.Width,actual.Height,0,0);
                        }
                        static UINT loggedWidth=0,loggedHeight=0;
                        if (actual.Width!=loggedWidth || actual.Height!=loggedHeight) {
                            loggedWidth=actual.Width; loggedHeight=actual.Height;
                            auto* screen=DXRenderer::getScreen();
                            Logging::Log(std::format("[D3D11] Source backbuffer={}x{} engine viewport={}x{} XR destination={}x{}",actual.Width,actual.Height,isValidPtr(screen)?screen->bufferWidth:0,isValidPtr(screen)?screen->bufferHeight:0,OpenXRService::swapchainWidth,OpenXRService::swapchainHeight));
                        }
                    }
                    if (SUCCEEDED(hr)) {
#ifdef BF2VR_DIAGNOSTICS
                        if(sourceTrace.Active()) {
                            if(rotation.active)
                                rotationSample=rotation.Begin(swapChain,desc,interval,flags,entry,
                                    lastHudProducer==uiPlacementFrame-1,lastHudBinding==uiPlacementFrame-1);
                            rotation.BeforeCopy(rotationSample,pDevice,pContext);
                            const auto sample=sourceTrace.SampleTexture(pDevice,pContext,backbuffer.Get(),desc.BufferDesc.Format,
                                OpenXRService::RenderEye(),OpenXRService::poseRevision,BF2Service::projectionEye,
                                BF2Service::projectionRevision,Runtime::swapCapturedEyes);
                            if(FAILED(sample)) {
                                sourceTrace.Stop();
                                Logging::Log("[EYE_TRACE] Source sampling failed",static_cast<int>(sample));
                            }
                        }
#endif
                        bool guardEligible=desc.BufferCount==3 && desc.SwapEffect==DXGI_SWAP_EFFECT_DISCARD;

                        const bool current=barrelValid && WeaponProbe::tracking &&
                            barrelRevision==OpenXRService::poseRevision && barrelEye==OpenXRService::RenderEye();
                        const bool gameplay=current && AllowGameplayHudTransform();
                        BF2Service::PublishEffectGrip(gameplay?barrelWeapon:0,barrelGrip);
#ifdef BF2VR_DIAGNOSTICS
                        guardEligible=guardEligible && !OpenXRService::sourcePair && !Runtime::swapCapturedEyes;
#endif
                        NativeEye::Present(pDevice,backbuffer.Get(),OpenXRService::swapchainWidth,
                            OpenXRService::swapchainHeight,OpenXRService::RenderEye(),
                            [](const std::string& line){Logging::Log(line);});
                        auto& high=NativeEye::composite;
                        const int index=OpenXRService::RenderEye();
                        bool useHigh=NativeEye::highRes && high.Matches(uiPlacementFrame-1,index);
                        if(NativeEye::highRes) {
                            static unsigned warmup=0,misses=0,hits=0;
                            if(++warmup==120) {
                                D3D11_TEXTURE2D_DESC d{};
                                backbuffer->GetDesc(&d);
                                NativeEye::request=NativeEye::TrialScale(d.Width,d.Height,
                                    OpenXRService::swapchainWidth,OpenXRService::swapchainHeight);
                                Logging::Log(std::format("[Scene] requested scale {}",NativeEye::request.load()));
                            }
                            // Hold scene resolution and GPU workload fixed. Only change
                            // the submitted source at the start of an eye pair.
                            static bool compareDesktop=false;
                            if(index==0) {
                                const bool held=GetForegroundWindow()==gameWindow &&
                                    (GetAsyncKeyState(VK_F8)&0x8000)!=0;
                                if(held!=compareDesktop) {
                                    compareDesktop=held;
                                    Logging::Log(held?"[Scene] F8 desktop composition":"[Scene] F8 high resolution requested");
                                }
                            }
                            if(useHigh) {
                                misses=0;
                                useHigh=!compareDesktop;
                                if(++hits<=2 || hits%600==0)
                                    Logging::Log(std::format("[Scene] composed {}x{} eye={} hits={}",high.side,high.side,index,hits));
                            } else if(warmup>120 && ++misses>=120) {
                                NativeEye::request=-1.f;
                                NativeEye::highRes=false;
                                Logging::Log("[Scene] No matching composition for 120 frames, restoring scale");
                            }
                        }
                        EyeCopy args{useHigh?high.target.texture.Get():backbuffer.Get(),
                            useHigh?high.format:desc.BufferDesc.Format,eye,UINT(OpenXRService::swapchainWidth),
                            UINT(OpenXRService::swapchainHeight),bool(OpenXRService::focusPair),guardEligible?index:-1};
                        hr=LiveRenderer().Copy(args);
                        if(hr!=S_OK) hr=frameBlitter->Copy(args.source,args.format,args.output,args.width,args.height,
                            1.f,nullptr,args.focus,args.eye);
                    }
                    if (FAILED(hr)) {
                        Logging::Log("[D3D11] Completed-frame capture failed", static_cast<int>(hr));
                        OpenXRService::xrExiting = true;
                    } else {
#ifdef BF2VR_DIAGNOSTICS
                        const int captureEye=OpenXRService::RenderEye();
                        if(eyeTrace.Active()) {
                            auto result=eyeTrace.Sample(pDevice,pContext,eye,captureEye,OpenXRService::poseRevision,
                                BF2Service::projectionEye,BF2Service::projectionRevision,Runtime::swapCapturedEyes);
                            if(FAILED(result)) { eyeTrace.Stop(); Logging::Log("[EYE_TRACE] Failed",static_cast<int>(result)); }
                            else if(!eyeTrace.Active()) Logging::Log("[EYE_TRACE] Finished");
                        }
                        if (capturePending && captureEye==0) { captureMask=3; capturePending=false; }
                        if (captureMask & (1u<<captureEye)) {
                            try {
                                EyePixels pixels;
                                const HRESULT read=ReadEyePixels(pDevice,pContext,eye,pixels);
                                if (FAILED(read)) {
                                    Logging::Log("[STEREO_CAPTURE] Readback failed",static_cast<int>(read)); captureMask=0;
                                } else {
                                    std::filesystem::create_directories(captureDirectory);
                                    std::ofstream file(captureDirectory/(captureEye ? "right.ppm" : "left.ppm"),std::ios::binary);
                                    file << "P6\n" << pixels.width << " " << pixels.height << "\n255\n";
                                    file.write(reinterpret_cast<const char*>(pixels.rgb.data()),static_cast<std::streamsize>(pixels.rgb.size()));
                                    if (!file) throw std::runtime_error("eye image file write failed");
                                    std::ofstream metadata(captureDirectory/"metadata.txt",std::ios::app);
                                    metadata << std::format("eye={} pose_revision={} projection_eye={} projection_revision={} swap_images={} dimensions={}x{}\n",captureEye,OpenXRService::poseRevision,BF2Service::projectionEye,BF2Service::projectionRevision,Runtime::swapCapturedEyes.load(),pixels.width,pixels.height);
                                    captureMask &= ~(1u<<captureEye);
                                    if (!captureMask) Logging::Log("[STEREO_CAPTURE] Pair saved to "+captureDirectory.string());
                                }
                            } catch (const std::exception& error) {
                                captureMask=0; capturePending=false;
                                Logging::Log(std::string("[STEREO_CAPTURE] Aborted: ")+error.what());
                            }
                        }
#endif
                        static bool firstCopy = true;
                        if (firstCopy) { Logging::Log("[D3D11] Completed game backbuffer captured into eye image"); firstCopy = false; }
                    }
                }
                if (!OpenXRService::xrExiting) {
                    if(PairCapture::pairedRun) {
                        auto& capture=LightingCapture::pair;
                        if(trial.ticket) {
                            const unsigned serial=PairCapture::verified.exchange(0);
                            bool valid=serial && serial==capture.serial && serial==PairCapture::trace.frame &&
                                (!lastSerial || serial==lastSerial+1) && capture.count==2 && capture.boundaries==12 &&
                                PairCapture::verifiedPose==OpenXRService::poseRevision;
                            // Publish once using the left-eye grip and matching camera.
                            if(PairCapture::preview) {
                                const bool aim=valid && barrelValid && WeaponProbe::tracking &&
                                    barrelRevision==OpenXRService::poseRevision && AllowGameplayHudTransform();
                                BF2Service::PublishEffectGrip(aim?barrelWeapon:0,barrelGrip);
                            }
                            static unsigned aaSamples=0;
                            static bool previousOff=false;
                            if(previousOff!=OpenXRService::aaOffPair || !completed) {
                                previousOff=OpenXRService::aaOffPair;
                                aaSamples=0;
                            }
                            ++aaSamples;
                            auto* currentHud=pairHudFrame==uiPlacementFrame-1?pairHud.Get():nullptr;
                            if(aaSamples==8 || aaSamples==30 || aaSamples%300==0)
                                Logging::Log(std::format("[StereoUI] hud={} resolve={} lateCopies={}",currentHud!=nullptr,
                                    capture.resolved!=0,capture.resolvedCopies));
                            if(aaSamples==1 || aaSamples==8 || aaSamples==30 || aaSamples%300==0)
                                Logging::Log(std::format("[PairAA] off={} sample={} leftCopies={} capped={} sharedTone={} valid={}",
                                    previousOff,aaSamples,capture.switches,capture.capped,capture.sharedTone,valid));
                            capture.sealed=true;
                            for(int i=0;i<2 && valid;++i) {
                                auto* image=capture.copies[2+i].Get();
                                valid=image && frameBlitter->Copy(image,DXGI_FORMAT_R11G11B10_FLOAT,trial.outputs[i],
                                    OpenXRService::swapchainWidth,OpenXRService::swapchainHeight,1.f,currentHud,false,-2,nullptr,1.f,0,false,true)==S_OK;
                            }
                            // Validate both GPU writes before enabling any visible layer.
                            const bool stop=PairCapture::preview && ((GetAsyncKeyState(VK_F12)&0x8000) ||
                                (!visibleStart && GetTickCount64()-startPreview>=12000));
                            std::array<XrFovf,2> fovs{};
                            for(unsigned i=0;i<2;++i) {
                                const auto& f=PairCapture::framing[i];
                                fovs[i]={f[0],f[1],f[2],f[3]};
                            }
                            const bool show=valid && !stop && PairCapture::preview && completed>=PairCapture::warmup;
                            if(show && !shown)Logging::Log(std::format("[PairXR] fixed warmup skipped={}",completed));
                            const bool released=show ? OpenXRService::FinishPair(trial.ticket,serial,
                                {capture.serial,PairCapture::trace.frame},&fovs) : OpenXRService::DiscardPair(trial.ticket);
                            if(show && released) {
                                const auto now=std::chrono::steady_clock::now();
                                if(!shown) {
                                    firstSubmit=now;
                                    visibleStart=GetTickCount64();
                                } else {
                                    const double gap=std::chrono::duration<double,std::milli>(now-lastSubmit).count();
                                    if(gap>longestMs)longestMs=gap;
                                    if(gap>25)++over25;
                                    if(gap>40)++over40;
                                }
                                lastSubmit=now;
                                ++shown;
                            }
                            if(!valid || !released || stop)Logging::Log(std::format("[PairXR] stop={} valid={} released={} serial={} mask={}",stop,valid,released,serial,capture.boundaries));
                            if(completed==0 || shown==1)Logging::Log(std::format("[PairXR] source L={} R={} U={} D={} shown={}",
                                fovs[0].angleLeft,fovs[0].angleRight,fovs[0].angleUp,fovs[0].angleDown,shown));
                            if(!PairCapture::preview)Logging::Log(std::format("[PairXR] serial={} pose={} passes={} mask={} wroteBoth={} released={}",
                                serial,OpenXRService::poseRevision,capture.count,capture.boundaries,valid,released));
                            trial={};
                            if(valid && released && !stop){++completed;if(!PairCapture::preview)--remaining;lastSerial=serial;}else remaining=0;
                            auto left=capture.copies[2],right=capture.copies[3];
                            capture={};capture.copies[2]=left;capture.copies[3]=right;
                            PairCapture::trace={};PairCapture::trigger=0;
                        } else OpenXRService::DiscardTrialFrame();
                        if(remaining && OpenXRService::PreparePair(trial)) {
                            if(PairCapture::preview) {
                                stereoEyeChange=WeaponProbe::OtherEye(fromOpenXR(trial.cameras[0]),
                                    fromOpenXR(trial.cameras[1]),Runtime::worldUnitsPerMeter.load());
                                UpdateWeaponMotion(ValidRigid(stereoEyeChange));
                                static int lastHands=-1;
                                const int hands=int(WeaponProbe::tracking) | (int(leftFocal>0)<<1) |
                                    (int(rightFocal>0)<<2) | (int(weaponProbe.stowed)<<3);
                                if(hands!=lastHands) {
                                    lastHands=hands;
                                    Logging::Log(std::format("[StereoHands] tracked={} left={} right={} stowed={}",
                                        WeaponProbe::tracking,leftFocal>0,rightFocal>0,weaponProbe.stowed));
                                }
                            }
                            if(!completed)PairCapture::restart=5;
                        } else {
                            Logging::Log(std::format("[PairXR] completed={} shown={} elapsedMs={}; resuming alternate eyes",completed,shown,GetTickCount64()-startPreview));
                            if(shown>1) {
                                const double seconds=std::chrono::duration<double>(lastSubmit-firstSubmit).count();
                                Logging::Log(std::format("[PairXR] visibleSeconds={:.2f} pairsPerSecond={:.2f} longestGapMs={:.2f} over25ms={} over40ms={}",
                                    seconds,(shown-1)/seconds,longestMs,over25,over40));
                            }
                            PairCapture::restart=0;
                            if(PairCapture::preview)Runtime::effects[Runtime::aaRow]=Runtime::defaultEffect(Runtime::aaRow);
                            PairCapture::preview=false;
                            PairCapture::pairedRun=false;
                            LightingCapture::enabled=false;capture={};
                            PairCapture::busy=false;
                        }
                    } else if(discardTrial || PairCapture::automatic)OpenXRService::DiscardTrialFrame();
                    else OpenXRService::FinishEye();

                    if(!PairCapture::pairedRun)UpdateWeaponMotion(OpenXRService::PrepareDraw());




                }
            }
            }
            if(autoHudDiscovery && hudEnabled && !startupSelection && !auditPending && !auditActive &&
                uiPlacementFrame>=nextHudDiscovery &&
                HudStartupSelection::NeedsRediscovery(uiPlacementFrame,lastHudProducer,lastHudBinding)) {
                startupSelection=true;startupFrames=0;startupConfirmation={};auditPending=true;
                Logging::Log("[HUD_STARTUP] HUD draw or binding lost; checking for replacement target");
            }
            if(auditPending) {
                auditDrawCount=0;
#ifdef BF2VR_DIAGNOSTICS
                auditRows.clear();auditRows.reserve(8192);
#endif
                auditSurfaces.clear();hudEvidence.clear();auditPending=false;auditActive=true;
            }
        }
    }
    // CPU duration includes any desktop/vsync/driver wait.
#ifdef BF2VR_DIAGNOSTICS
    const auto presentStart = Timing::Clock::now();
#endif
    const HRESULT result = presentHook.call<HRESULT>(swapChain, interval, flags);
#ifdef BF2VR_DIAGNOSTICS
    if(rotationSample.generation) {
        const auto elapsed=std::chrono::duration_cast<std::chrono::microseconds>(Timing::Clock::now()-presentStart).count();
        const auto after=RotationTrace::Read(swapChain,rotationSample.effect);
        std::lock_guard lock(Runtime::mutex);
        if(rotation.active && rotationSample.generation==rotation.generation && rotatedTrace.Active()) {
            // Discard swapchains provide no guarantee of preservation. Observe
            // only; never feed these pixels back into rendering. Row N here
            // precedes source N+1 only if the Present counts are consecutive.
            Microsoft::WRL::ComPtr<ID3D11Texture2D> next;
            DXGI_SWAP_CHAIN_DESC desc{};
            HRESULT sample=E_FAIL;
            if(Runtime::enabled && result==S_OK && swapChain==pSwapChain &&
               SUCCEEDED(swapChain->GetDesc(&desc)) &&
               SUCCEEDED(swapChain->GetBuffer(0,IID_PPV_ARGS(&next)))) {
                sample=rotatedTrace.SampleTexture(pDevice,pContext,next.Get(),desc.BufferDesc.Format,
                    0,rotationSample.seq,0,static_cast<uint64_t>(after.count),false);
            }
            if(FAILED(sample) || !sourceTrace.Active()) {
                if(rotatedTrace.Active())rotatedTrace.Stop();
                Logging::Log(FAILED(sample) ? "[EYE_TRACE] Post-Present sampling stopped early" :
                                             "[EYE_TRACE] Post-Present sampling finished");
            }
        }
        rotation.Finish(rotationSample,after,result,elapsed,!sourceTrace.Active());
    }
    if (gamePresent) { Timing::Elapsed(Timing::DesktopPresent, presentStart); Timing::Report(); }
#endif
    return result;
}
int D3DService::CaptureResources() {
    // Injection can precede Frostbite's DX11 renderer/window initialization.
    // Give it a bounded interval to appear instead of disabling the mod on the first miss.
    constexpr unsigned attempts=100;
    for(unsigned attempt=0;attempt<attempts;++attempt) {
        pDevice=DXRenderer::getDevice();
        pContext=DXRenderer::getContext();
        gameWindow=FindWindowW(L"Frostbite",L"STAR WARS Battlefront II");
        if(pDevice && pContext && gameWindow)break;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if(!pDevice || !pContext || !gameWindow) {
        Logging::Log(std::format("[D3D11] Renderer lookup timed out: device={} context={} window={} root=0x{:X}",
            pDevice!=nullptr,pContext!=nullptr,gameWindow!=nullptr,
            IsReadable(reinterpret_cast<void*>(OFFSETDXRENDERER),sizeof(uintptr_t))?
                *reinterpret_cast<uintptr_t*>(OFFSETDXRENDERER):0));
        return -1;
    }
    Logging::Log("[D3D11] Game renderer, device, context and window found");
    DxgiProbe probe;
    const HRESULT hr = probe.Create(pDevice);
    if (FAILED(hr)) { Logging::Log("[D3D11] DXGI method probe failed", static_cast<int>(hr)); return -1; }
    frameBlitter = std::make_unique<FrameBlitter>();
    const HRESULT blitHr = frameBlitter->Initialize(pDevice, pContext);
    if (FAILED(blitHr)) { Logging::Log("[D3D11] Isolated frame-copy pipeline unavailable", static_cast<int>(blitHr)); return -1; }

    flashAnchorReady=flashAnchor.Initialize(pDevice,pContext);
    if(!flashAnchorReady)Logging::Log("[FLASH] Anchor unavailable");
    if(FAILED(weaponProbe.Initialize(pDevice,pContext)))
        Logging::Log("[WEAPON] Weapon transform unavailable");

    presentAddress = probe.PresentAddress();
    pSwapChain = nullptr;
    Logging::Log("[D3D11] Captured real IDXGISwapChain::Present from temporary hidden probe");
    return 0;
}
int D3DService::Initialize() {
    if (!InstallGraphicsHook(presentHook, presentAddress, reinterpret_cast<void*>(PresentDetour), "DXGI Present")) return -1;
    // Method slots verified against installed D3D11 SDK interface definition.
    auto** methods=*reinterpret_cast<void***>(pContext);
    if(PairCapture::automatic)
        InstallGraphicsHook(resolveDispatchHook,methods[41],reinterpret_cast<void*>(ResolveDispatch),"Stereo resolve inspection");
    if(LightingCapture::enabled)
        InstallGraphicsHook(bindTrialHook,methods[33],reinterpret_cast<void*>(BindTrial),"HDR target transition");
    if(LightingCapture::enabled)
        InstallGraphicsHook(clearTrialHook,methods[50],reinterpret_cast<void*>(ClearTrial),"HDR pre-clear capture");
    if(InstallGraphicsHook(drawHook,methods[13],reinterpret_cast<void*>(DrawDetour),"Draw audit"))auditMethods|=1;
    if(InstallGraphicsHook(indexedHook,methods[12],reinterpret_cast<void*>(IndexedDetour),"DrawIndexed audit"))auditMethods|=2;
    if(InstallGraphicsHook(indexedInstancedHook,methods[20],reinterpret_cast<void*>(IndexedInstancedDetour),"DrawIndexedInstanced audit"))auditMethods|=4;
    if(InstallGraphicsHook(instancedHook,methods[21],reinterpret_cast<void*>(InstancedDetour),"DrawInstanced audit"))auditMethods|=8;
#ifdef BF2VR_DIAGNOSTICS
    InstallGraphicsHook(indirectHooks[0],methods[39],reinterpret_cast<void*>(TraceIndirect<0>),"Indexed indirect FX audit");
    InstallGraphicsHook(indirectHooks[1],methods[40],reinterpret_cast<void*>(TraceIndirect<1>),"Indirect FX audit");
#endif
    hudHookReady=InstallGraphicsHook(resourcesHook,methods[8],reinterpret_cast<void*>(ResourcesDetour),"PS resource HUD transform");
    if(Runtime::desktopAuditOnly || Runtime::hudAnchorsEnabled) {
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> deferred;
        if(SUCCEEDED(pDevice->CreateDeferredContext(0,&deferred))) {
            auto** dm=*reinterpret_cast<void***>(deferred.Get());
#ifdef BF2VR_DIAGNOSTICS
            if(dm[39]!=methods[39])InstallGraphicsHook(indirectHooks[2],dm[39],reinterpret_cast<void*>(TraceIndirect<2>),"Deferred indexed indirect FX audit");
            if(dm[40]!=methods[40])InstallGraphicsHook(indirectHooks[3],dm[40],reinterpret_cast<void*>(TraceIndirect<3>),"Deferred indirect FX audit");
#endif
            if(dm[8]!=methods[8])InstallGraphicsHook(deferredResourcesHook,dm[8],reinterpret_cast<void*>(DeferredResources),"Alternate PS resource entry");
            if(dm[13]!=methods[13])InstallGraphicsHook(deferredDrawHook,dm[13],reinterpret_cast<void*>(DeferredDraw),"Deferred Draw metadata");
            if(dm[12]!=methods[12])InstallGraphicsHook(deferredIndexedHook,dm[12],reinterpret_cast<void*>(DeferredIndexed),"Deferred DrawIndexed metadata");
            if(dm[20]!=methods[20])InstallGraphicsHook(deferredIndexedInstancedHook,dm[20],reinterpret_cast<void*>(DeferredIndexedInstanced),"Deferred DrawIndexedInstanced metadata");
            if(dm[21]!=methods[21])InstallGraphicsHook(deferredInstancedHook,dm[21],reinterpret_cast<void*>(DeferredInstanced),"Deferred DrawInstanced metadata");
        }
    }
    MenuInput::Initialize(gameWindow);
    // Capture only the finished backbuffer at Present. Replaying arbitrary
    // engine Draw passes into the eye targets mixes incompatible postprocess data.
    Logging::Log("[D3D11] Completed-frame capture enabled");
    return 0;
}
int D3DService::Uninitialize() {
#ifdef BF2VR_DIAGNOSTICS
    rotation.Stop();
    if(rotatedTrace.Active())rotatedTrace.Stop();
    if(eyeTrace.Active())eyeTrace.Stop();
    if(sourceTrace.Active())sourceTrace.Stop();
#endif
    uiAnchors.clear();
#ifdef BF2VR_DIAGNOSTICS
    MarkerGeometryAudit::Cancel();
#endif
    MenuInput::Shutdown();hudEnabled=false;menuTransform.reset();
    selectedHudTargetKey=nullptr;selectedHudTarget.Reset();
    pairHud.Reset();pairHudFrame=~0ull;
    hudOverlayTarget.Reset();hudOverlayView.Reset();hudOverlayFrame=~0ull;
    selectedHudView.Reset();selectedHudResource.Reset();selectableSurfaces.clear();hudTransform.reset();
    auditActive=false;auditPending=false;startupSelection=false;autoHudDiscovery=false;
    auditSurfaces.clear();
    LightingCapture::pair={};
    LightingCapture::exposure={};
    PairCapture::trace={};
    NativeEye::composite={};
    LiveRenderer().Stop();
    frameBlitter.reset();
    // Detours stay resident and pass through; removing live trampolines is unsafe.
    return 0;
}
}
