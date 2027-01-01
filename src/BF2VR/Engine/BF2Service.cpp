// Copyright Ethan Porcaro

// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.

#include <ViewTrace.h>
#include <ViewPairTrial.h>
#include <PairCapture.h>
#include <Engine/BF2Service.h>
#include <NativeEye.h>
#include <OpenXRService.h>
#include <Classes.h>
#include <Logging.h>
#include <ActionsService.h>
#include <D3DService.h>
#include <Runtime.h>
#include <Timing.h>
#include <CameraAnchor.h>
#include <WeaponRay.h>
#include <VisualOverrides.h>
#include <AimProjection.h>
#include <unordered_map>
#include <intrin.h>
#include <format>
#ifdef BF2VR_DIAGNOSTICS
#include "../Rendering/FlashTrace.h"
#endif
#include <fstream>
#include <iomanip>
#include <vector>
#include <string_view>
#include <cctype>
#include <algorithm>

namespace BF2VR {
namespace {
TaaOverride taa;
// Verify the cached world settings pointer against the engine registry.
uintptr_t ReadWord(uintptr_t addr) {
    return IsReadable(reinterpret_cast<void*>(addr),8) ? *reinterpret_cast<const uintptr_t*>(addr) : 0;
}
template<class T> T* SettingsObject(uintptr_t type,uintptr_t vtable) {
    auto registry=ReadWord(GameAddress(0x143d13950));
    if(!registry || !IsReadable(reinterpret_cast<void*>(registry),0xb4))return nullptr;
    auto buckets=ReadWord(registry+0xa8);
    auto count=*reinterpret_cast<const uint32_t*>(registry+0xb0);
    if(!buckets || !count || count>65536)return nullptr;
    auto node=ReadWord(buckets+8*(type%count));
    for(int i=0;node && i<32;++i,node=ReadWord(node+16)) {
        if(ReadWord(node)!=type)continue;
        auto address=ReadWord(node+8);
        MEMORY_BASIC_INFORMATION page{};
        if(!address || address%8 || !VirtualQuery(reinterpret_cast<void*>(address),&page,sizeof(page)) ||
            page.State!=MEM_COMMIT || page.Protect!=PAGE_READWRITE ||
            reinterpret_cast<uintptr_t>(page.BaseAddress)+page.RegionSize-address<sizeof(T) ||
            ReadWord(address)!=vtable || ReadWord(node+8)!=address)return nullptr;
        return reinterpret_cast<T*>(address);
    }
    return nullptr;
}
bool aaInactive=false;
void ApplyEffects(WorldRenderSettings* world,bool enable) {
    static VrEffectDefaults defaults;
    static DisableEffect<bool> local,lens,sky,outdoor;
    static DisableEffect<int32_t> dof;
    static DisableEffect<float> strength;
    // Verified registry type and vtable, expressed relative to the game image.
    constexpr uintptr_t imageBase=0x140000000ULL;
    constexpr uintptr_t postTypeRva=0x45ba400, postVtableRva=0x3108ae8;
    static_assert(imageBase+postTypeRva==0x1445ba400ULL && imageBase+postVtableRva==0x143108ae8ULL);
    const auto postType=GameAddress(imageBase+postTypeRva);
    const auto postVtable=GameAddress(imageBase+postVtableRva);
    auto* post=SettingsObject<PostEffects>(postType,postVtable);
    // The post-process cache can be unpopulated during gameplay. Require a
    // stable registry lookup in that case and reject conflicting cache entries.
    const auto cachedPost=ReadWord(GameAddress(0x143d7d070));
    if(cachedPost) {
        if(reinterpret_cast<uintptr_t>(post)!=cachedPost)post=nullptr;
    } else if(post && post!=SettingsObject<PostEffects>(postType,postVtable)) {
        post=nullptr;
    }
    auto valid=[](const bool& field){return *reinterpret_cast<const unsigned char*>(&field)<=1;};
    if(post && (!valid(post->screenSpaceRaytrace) || !valid(post->lensDistortion) ||
        !std::isfinite(post->forceDofBlurFactor) || post->forceDofEnable < -1 || post->forceDofEnable>1))post=nullptr;
    defaults.Update(world,post,enable,Runtime::effects[1]!=0,Runtime::effects[2]!=0);
    auto off=[enable](int index){return enable && Runtime::effects[index].load()!=0;};
    static AaOverride aa;
    static int lastMode=-1;
    Runtime::aaAvailable=aa.Update(world,enable && OpenXRService::aaOffPair) && enable;
    aaInactive=Runtime::aaAvailable && world->postProcessAaMode==0;
    if(Runtime::aaAvailable && lastMode!=world->postProcessAaMode) {
        lastMode=world->postProcessAaMode;
        Logging::Log(std::format("[AA] Post-process mode={} jitter count={}",lastMode,world->temporalAaJitterCount));
    }
    Runtime::worldAvailable=world && enable;
    const bool available=post && enable;
    static int previous=-1;
    if(previous!=int(available)) {
        previous=int(available);
        Logging::Log(available ? "[VISUAL] Post-process controls available" : "[VISUAL] Post-process controls unavailable");
    }
    Runtime::postAvailable=available;
    if(world) {
        local.Update(world->localReflectionEnable,off(0));
        sky.Update(world->skyLightingEnable,off(6));
        outdoor.Update(world->outdoorLightEnable,off(7));
    }
    if(post) {
        lens.Update(post->lensDistortion,off(4));
        static bool loggedStereoLens=false;
        if(!PairCapture::preview)loggedStereoLens=false;
        else if(!loggedStereoLens) {
            Logging::Log(std::format("[PairXR] lensDistortion={} screenSpaceRaytrace={}",post->lensDistortion,post->screenSpaceRaytrace));
            loggedStereoLens=true;
        }
        const bool noDof=off(5);
        dof.Update(post->forceDofEnable,noDof);
        strength.Update(post->forceDofBlurFactor,noDof);
    }

}
void UpdateVisuals(bool enable) {
    auto* world=SettingsObject<WorldRenderSettings>(GameAddress(0x144552f10),GameAddress(0x143013a68));
    if(world!=WorldRenderSettings::GetInstance())world=nullptr;
    if(world) {
        auto bytes=reinterpret_cast<const unsigned char*>(world);
        if(bytes[0x573]>1 || bytes[0x1ac]>1 || bytes[0x1e8]>1 || bytes[0x510]>1 ||
           !std::isfinite(world->aaDisocclusionFactor))world=nullptr;
    }
    ApplyEffects(world,enable);
    const float desired=Runtime::taaPercent.load()/100.f;
    const bool applied=taa.Update(world,enable && !(PairCapture::preview && !OpenXRService::aaOffPair),desired);
    static bool recorded=false;
    if(!PairCapture::preview)recorded=false;
    if(PairCapture::preview && world && !recorded) {
        recorded=true;
        Logging::Log(std::format("[PairXR] Game AA={} rejection={} motionBlur={} postAvailable={}",
            world->postProcessAaMode,world->aaDisocclusionFactor,world->motionBlurEnable,Runtime::postAvailable.load()));
    }
    if(Runtime::visualEnabled.exchange(applied)!=applied)
        Logging::Log(applied?"[VISUAL] TAA rejection override active":"[VISUAL] TAA override inactive");
}
std::unordered_map<GameRenderSettings*, float> fovSnapshots;
float appliedFov=Runtime::defaultCameraFov;
CameraAnchor cameraAnchor;
#ifdef BF2VR_DIAGNOSTICS
struct PoseSample {
    ULONGLONG tick;
    uint64_t revision;
    int eye;
    bool tracked,reset;
    Vec4 input,native,center,eyePos,output,forward;
};
std::vector<PoseSample> samples;
bool tracing=false;
#endif
StartupLift startupLift;
RenderView* anchorOwner=nullptr;
thread_local bool pairPending=false;
Matrix4 hudNative{},hudEye{},hudProjection{},hudSourceProjection{};bool hudCameraValid=false,hudProjectionValid=false,hudTrial=false;
}

#ifdef BF2VR_DIAGNOSTICS
void BF2Service::StartPoseTrace() {
    std::lock_guard lock(Runtime::mutex);
    samples.clear();
    samples.reserve(16384);
    tracing=true;
}
void BF2Service::SavePoseTrace(const std::filesystem::path& path) {
    std::vector<PoseSample> rows;
    {
        std::lock_guard lock(Runtime::mutex);
        tracing=false;
        rows.swap(samples);
    }
    std::ofstream file(path);
    file<<"tick,revision,eye,tracked,reset,inputX,inputY,inputZ,nativeX,nativeY,nativeZ,headX,headY,headZ,eyeX,eyeY,eyeZ,outX,outY,outZ,forwardX,forwardY,forwardZ\n"<<std::setprecision(9);
    for(const auto& r:rows) {
        file<<r.tick<<','<<r.revision<<','<<r.eye<<','<<r.tracked<<','<<r.reset;
        for(auto v:{r.input,r.native,r.center,r.eyePos,r.output,r.forward})
            file<<','<<v.x<<','<<v.y<<','<<v.z;
        file<<'\n';
    }
    file.close();
    Logging::Log(file ? std::format("[POSE] Saved {} camera samples",rows.size()) : "[POSE] Save failed");
}
#endif

RenderView* BF2Service::PrepareCamera(RenderView* a2) {
#ifdef BF2VR_DIAGNOSTICS
    Timing::Scope timing(Timing::CameraPrepare);
#endif
    RenderView* toReturn = a2;

    std::lock_guard lock(Runtime::mutex);
    if (!Runtime::enabled || !OpenXRService::xrRunning || !OpenXRService::poseValid) {
        return toReturn;
    }

    GameRenderer* gameRenderer = GameRenderer::GetInstance();
    if (!isValidPtr(gameRenderer)) {
        return toReturn;
    }
    if (a2 != gameRenderer->renderView) return toReturn;

    // The native camera FOV is independent of the optional post-processing hooks.
    // Only change the observed default on the verified renderer layout.
    auto* settings=gameRenderer->gameRenderSettings;

    if (Runtime::projectionEnabled && Runtime::nativeSubmissionFov && isValidPtr(settings) &&
        (settings->forceFov == -1.f || (fovSnapshots.count(settings) && settings->forceFov==appliedFov)) && std::isfinite(settings->resolutionScale) &&
        settings->resolutionScale >= .25f && settings->resolutionScale <= 2.f) {
        const auto scaleRequest=NativeEye::request.load();
        if(scaleRequest!=0 && NativeEye::trial.Step(settings,settings->resolutionScale,scaleRequest))
            Logging::Log(std::format("[NativeEye] engine scale {} -> {}",scaleRequest>0?NativeEye::trial.prior:NativeEye::trial.applied,settings->resolutionScale));
        fovSnapshots.try_emplace(settings,settings->forceFov);
        appliedFov=Runtime::cameraFov.load();
        if(settings->forceFov!=appliedFov) settings->forceFov=appliedFov;
        static bool logged=false;
        if (!logged) { Logging::Log(std::format("[BF2] Native camera FOV set to {:.0f} degrees",appliedFov)); logged=true; }
    }

    static bool cameraLogged = false;
    if (!cameraLogged) { Logging::Log("[BF2] Main camera transform override reached"); cameraLogged = true; }
    if (Runtime::poseEnabled) {
    if (Runtime::followCharacterCamera) {
        const bool reset=anchorOwner!=a2;
        if(reset) { cameraAnchor.Reset();anchorOwner=a2; }
        if(OpenXRService::RenderEye()==0 && startupLift.Sample(
            OpenXRService::xrFrameState.predictedDisplayTime*1e-9,headCenterMatrix.o.y,
            OpenXRService::poseTracked && OpenXRService::xrFocused)) {
            cameraAnchor.Recenter();
            Logging::Log("[CAMERA] Startup headset lift settled; recentered");
        }
        Matrix4 followed{};
        if(cameraAnchor.Apply(a2->transform,viewMatrix,headCenterMatrix,followed,Runtime::worldUnitsPerMeter.load())) {
            hudCameraValid=cameraAnchor.Native(hudNative);
#ifdef BF2VR_DIAGNOSTICS
            if(tracing && samples.size()<16384 && hudCameraValid)
                samples.push_back({GetTickCount64(),OpenXRService::poseRevision,OpenXRService::RenderEye(),
                    OpenXRService::poseTracked,reset,a2->transform.o,hudNative.o,headCenterMatrix.o,
                    viewMatrix.o,followed.o,followed.z});
#endif
            a2->transform=followed;hudEye=followed;
        } else hudCameraValid=false;
#ifdef BF2VR_DIAGNOSTICS
    } else {
    a2->transform = viewMatrix;

    // Get player position if player is even in the game
    GameContext* gameContext = GameContext::GetInstance();
    if (isValidPtr(gameContext)) {
        // Game context valid
        ClientPlayerManager* clientPlayerManager = gameContext->clientPlayerManager;
        if (isValidPtr(clientPlayerManager)) {
            // Player manager valid
            ClientPlayer* localPlayer = clientPlayerManager->localPlayer;
            if (isValidPtr(localPlayer)) {
                // Local player valid
                ClientControllableEntity* soldier = localPlayer->controlledcontrollable;
                if (isValidPtr(soldier)) {
                    // Solider valid
                    ClientSoldierPrediction* soldierPrediction = soldier->clientSoldierPrediction;

                    if (isValidPtr(soldierPrediction)) {
                        a2->transform.o.x += soldierPrediction->location.x - .2f;  // 3rd person offset
                        a2->transform.o.y += soldierPrediction->location.y - soldier->HeightOffset + 3.1f;
                        a2->transform.o.z += soldierPrediction->location.z;

                    }
                }
            }
        }
    }
#endif
    }
    }

    UpdateVisuals(Runtime::cameraEnabled && !Runtime::desktopAuditOnly);

#ifdef BF2VR_DIAGNOSTICS
    if (!Runtime::poseEnabled || Runtime::followCharacterCamera) return toReturn;
    // Invalid or lost hand tracking must never drive the aimer.
    if (!ActionsService::handValid[1]) return toReturn;
    // Calculate aim angles
    const auto [hq0, hq1, hq2, hq3] = ActionsService::handLocations[1].pose.orientation;
    Vec3 aimEuler = eulerFromQuat({hq0, hq1, hq2, hq3});

    // Update aim angles
    LocalAimer* localAimer = LocalAimer::GetInstance();
    if (isValidPtr(localAimer)) {
        AimingComponentSwitch* viewAngleSwitch = localAimer->aimingComponentSwitch;
        if (isValidPtr(viewAngleSwitch)) {
            // Attempt to set the primary angle
            if (isValidPtr(viewAngleSwitch->primary)) {
                // The correct viewangle will start with 12 0xff bytes
                int i = 0;
                while (i < 12) {
                    if (viewAngleSwitch->primary->signature[i] != 0xFF) {
                        break;
                    }
                    i++;
                }
                if (i == 12) {
                    viewAngleSwitch->primary->pitch = aimEuler.z - 1.22173f;
                    viewAngleSwitch->primary->yaw = -aimEuler.y + 3.14159f;
                    return toReturn;
                }
            }

            // Attempt to set the secondary
            if (isValidPtr(viewAngleSwitch->secondary)) {
                // The correct viewangle will start with 12 0xff bytes
                int i = 0;
                while (i < 12) {
                    if (viewAngleSwitch->secondary->signature[i] != 0xFF) {
                        break;
                    }
                    i++;
                }
                if (i == 12) {
                    viewAngleSwitch->secondary->pitch = aimEuler.z - 1.22173f;
                    viewAngleSwitch->secondary->yaw = -aimEuler.y + 3.14159f;
                    return toReturn;
                }
            }
        }
    }

    // Aim was not set
#endif
    return toReturn;
}

namespace {
bool HasCurrentHudProjection() {
    return Runtime::cameraEnabled && Runtime::poseEnabled && Runtime::followCharacterCamera &&
        OpenXRService::xrRunning && OpenXRService::poseValid &&
        BF2Service::projectionEye == OpenXRService::RenderEye() &&
        BF2Service::projectionRevision == OpenXRService::poseRevision && hudCameraValid && hudProjectionValid;
}
const Matrix4& CurrentHudImageProjection() {
    return HudImageProjection(hudSourceProjection, hudProjection, Runtime::nativeSubmissionFov && !hudTrial);
}
}

// Local infantry only. Read both transforms together and reject a despawn or swap.
static bool LocalWeaponPoses(Matrix4& model,Matrix4& muzzle,uintptr_t& owner,uintptr_t& equipped,uintptr_t* localPlayer=nullptr) {
    const auto base=GameAddress(0x140000000);
    auto word=[](uintptr_t address) {
        uintptr_t value{};
        return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(address),
                                 &value,sizeof(value),nullptr) ? value : uintptr_t{};
    };
    auto child=[&](uintptr_t parent,uintptr_t offset,uintptr_t type) {
        const auto address=parent ? word(parent+offset) : 0;
        return address && word(address)==base+type ? address : uintptr_t{};
    };
    const auto context=child(base,0x3ee9a28,0x2fc3fe0);
    const auto manager=child(context,0x58,0x319da60);
    const auto player=child(manager,0x568,0x319db58);
    const auto soldier=child(player,0x210,0x322e178);
    const auto component=child(soldier,0xa00,0x3147358);
    const auto weapon=child(soldier,0xa28,0x3146678);
    struct Pair { Matrix4 model; unsigned char gap[0x60]; Matrix4 muzzle; } pair{};
    static_assert(offsetof(Pair,muzzle)==0xa0);
    if(!component||!weapon||!ReadProcessMemory(GetCurrentProcess(),
       reinterpret_cast<const void*>(component+0x2e0),&pair,sizeof(pair),nullptr)||
       word(player+0x210)!=soldier||word(soldier+0xa00)!=component||word(soldier+0xa28)!=weapon)return false;
    if(localPlayer)*localPlayer=player;
    model=pair.model;muzzle=pair.muzzle;owner=soldier;equipped=weapon;
    return true;
}

bool BF2Service::WeaponPoses(Matrix4& model,Matrix4& muzzle,uintptr_t& equipped,uintptr_t* player) {
    uintptr_t owner{};
    return LocalWeaponPoses(model,muzzle,owner,equipped,player);
}


namespace {
struct EffectGrip { uintptr_t weapon{}; Matrix4 world{}; ULONGLONG at{}; Matrix4 previous{}; float dt{}; };
#ifdef BF2VR_DIAGNOSTICS
std::atomic<unsigned> advancedFlash{};
void AdvanceFlash(const EffectGrip& grip,const Matrix4& local,Vec4& origin){
    if(!(GetAsyncKeyState(VK_F3)&0x8000))return;
    constexpr float lead=.032f;
    if(LeadFlash(grip.previous,local,grip.dt,lead,origin))++advancedFlash;
}
#endif
EffectGrip effectGrip{},flashGrip{};
#ifdef BF2VR_DIAGNOSTICS
std::atomic<unsigned> earlyFlash{};
#endif
EffectGrip FlashPoseLocked(){
    if(effectGrip.weapon && flashGrip.weapon==effectGrip.weapon &&
       GetTickCount64()-flashGrip.at<=50){
#ifdef BF2VR_DIAGNOSTICS
        ++earlyFlash;
#endif
        return flashGrip;
    }
    return effectGrip;
}
std::mutex gripLock;
std::atomic<bool> aimReady{},vrFxReady{};
#ifdef BF2VR_DIAGNOSTICS
std::atomic<unsigned> previewMode{3};
std::atomic<bool> auditOtherEffects{};
#endif
SafetyHookMid visualSpawnHook;
struct VisualEvent {
    char asset[144]{};
    Matrix4 pose{};
    uintptr_t caller{}, registers[8]{};
    ULONGLONG time{};
    bool cooling{}, eligible{}, shifted{};
    unsigned parts{3};
    bool projectile{};
    Vec4 flashLocal{};bool measuredFlash{};
    float speed{},startError{},nativeDot{},trackedDot{};
};
#ifdef BF2VR_DIAGNOSTICS
constexpr unsigned visualCapacity=2048;
struct VisualBatch {
    VisualEvent events[visualCapacity]{};
    unsigned count{};
};
std::mutex visualLock;
VisualBatch visualBuffers[2]{};
unsigned writing{};
std::atomic<unsigned> visualCalls{},visualDropped{};
bool CoolingAsset(std::string_view path) {
    for(std::string_view token:{"cool","heat","vent","reload","steam"})
        if(std::search(path.begin(),path.end(),token.begin(),token.end(),
            [](unsigned char a,unsigned char b){return std::tolower(a)==b;})!=path.end())return true;
    return false;
}
#endif
// Compare the requested position against the queued effect immediately
// before dispatch. Match once by asset and position, with a short lifetime.
SafetyHookMid dispatchProbe[2];
struct DispatchSample {
    uintptr_t asset{};
    ULONGLONG time{};
    Vec4 native{},requested{};
    bool flash{},shifted{};
    Vec4 delta{};
    Matrix4 motion{};
    unsigned parts{3};
    uintptr_t weapon{};
    Matrix4 gripToFlash{};
};
#ifdef BF2VR_DIAGNOSTICS
std::atomic<unsigned> flashFollow{},flashFallback{};
#endif
std::mutex dispatchLock;
DispatchSample pending[64]{};
unsigned pendingIndex{};
#ifdef BF2VR_DIAGNOSTICS
struct DispatchCounts { unsigned seen{},baseline{},shifted{},original{},other{},secondary{},separate{}; };
DispatchCounts dispatchCounts[2]{};
#endif
float PositionError(Vec4 a,Vec4 b){
    const float x=a.x-b.x,y=a.y-b.y,z=a.z-b.z;
    return x*x+y*y+z*z;
}
#ifdef BF2VR_DIAGNOSTICS
SafetyHookMid comparisonHook;
void CompareFlash(safetyhook::Context& ctx){
    if(!Runtime::enabled||!aimReady||!ctx.rdx||ctx.rbp<0x60)return;
    EffectGrip grip{};
    {
        std::lock_guard guard(gripLock);
        grip=effectGrip;
    }
    if(!grip.weapon||GetTickCount64()-grip.at>80)return;
    auto read=[](uintptr_t address,auto& dst){
        return address && ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(address),&dst,sizeof(dst),nullptr);
    };
    uintptr_t name{},weapon{},soldier{};
    char label[96]{};
    Matrix4 pose{},model{},socket{};
    if(!read(ctx.rdx+0x18,name)||!read(name,label)||!BlasterFlash(std::string_view(label,strnlen(label,sizeof(label))))||
       !read(ctx.rbp-0x60,pose)||!ValidRigid(pose)||!LocalWeaponPoses(model,socket,soldier,weapon)||
       weapon!=grip.weapon||!ValidRigid(socket)||!FlashSocketMatch(ComposeRigid(InverseRigid(socket),pose)))return;
    DWORD pid{};
    GetWindowThreadProcessId(GetForegroundWindow(),&pid);
    WeaponPlacement placement{};
    if(pid!=GetCurrentProcessId()||!PlaceWeapon(grip.world,model,socket,placement))return;
    const auto& p=placement.muzzle.o;
    if(FlashTrace::BeginFlash(boreProfile.load(),weapon,p.x,p.y,p.z)){
        ctx.rdx=0;
        ctx.rip=GameAddress(0x14187f5aa);
    }
}
#endif
SafetyHookMid rifleInit,flashSelection;
std::atomic<unsigned> replacedFlash{},originalFlash{};
// Match the stack-local descriptor already placed at the tracked socket.
// Keep the native asset and its normal lifetime. Leave the optional handle
// empty as initialized by the engine, without copying or releasing a handle.
struct PendingFlash {uintptr_t descriptor{},asset{};ULONGLONG time{};};
thread_local PendingFlash pendingFlash{};
template<class T> bool ReadFx(uintptr_t address,T& value);
void FreeFlash(safetyhook::Context& ctx){
    auto request=pendingFlash;
    pendingFlash={};
    if(!request.descriptor || !Runtime::enabled || request.descriptor!=ctx.rbp+0x170 ||
       GetTickCount64()-request.time>30)return;
    uintptr_t asset{};unsigned handle{};
    if(!ReadFx(request.descriptor+0x98,asset)||asset!=request.asset||
       !ReadFx(request.descriptor+0x40,handle)||handle)return;
    // Preserve the original 16-byte store before skipping just the handle copy.
    static_assert(sizeof(ctx.xmm13)==16);
    memcpy(reinterpret_cast<void*>(ctx.rbp+0x240),&ctx.xmm13,16);
    ctx.rip=GameAddress(0x14187f57e);
#ifdef BF2VR_DIAGNOSTICS
    ++FlashTrace::flashes;
    ++replacedFlash;
#endif
}
struct ShotSample { uintptr_t weapon{}; ULONGLONG time{}; };
ShotSample lastShot{},colorSample{};
Vec4 flashOrigin{};
bool clusterFlash{};
float flashExtension{};
int trailColor{};
#ifdef BF2VR_DIAGNOSTICS
std::atomic<unsigned> observedSpeed{},rejectedVelocity{};
#endif
CoolingWindow coolingWindow{};
#ifdef BF2VR_DIAGNOSTICS
std::atomic<unsigned> nearbyShots{},ownedShots{},aimedShots{},baselineShots{},initCalls{};
#endif
void AimRifle(safetyhook::Context& ctx){
    if(!Runtime::enabled||!aimReady||Runtime::desktopAuditOnly)return;
#ifdef BF2VR_DIAGNOSTICS
    ++initCalls;
#endif
    if(abilityProbe && (boreProfile==30225 || (abilitySlot==2 && GetTickCount64()-abilityStart.load()<4500)) &&
       ctx.rdi && ctx.rbx && ctx.r15==ctx.rdi+0x1a0){
        Matrix4 model{},socket{};
        uintptr_t shooter{},soldier{},weapon{},player{};
        memcpy(&shooter,reinterpret_cast<void*>(ctx.rbx),sizeof(shooter));
        if(LocalWeaponPoses(model,socket,soldier,weapon,&player) && ValidRigid(socket)){
            Vec4 a{},b{},v{};
            memcpy(&a,reinterpret_cast<void*>(ctx.rdi+0x1e0),sizeof(a));
            memcpy(&b,reinterpret_cast<void*>(ctx.rdi+0x210),sizeof(b));
            memcpy(&v,reinterpret_cast<void*>(ctx.rdi+0x1a0),sizeof(v));
            auto rel=InverseRigid(socket);rel.o={};
            auto u=EffectPoint(rel,v);
            if(PositionError(a,socket.o)<4.f || PositionError(b,socket.o)<4.f || shooter==player || shooter==soldier)
            Logging::Log(std::format("[Dart] profile={} owned={} start={:.3f} tip={:.3f} localV={:.2f},{:.2f},{:.2f}",
                boreProfile.load(),shooter==player || shooter==soldier,std::sqrt(PositionError(a,socket.o)),std::sqrt(PositionError(b,socket.o)),u.x,u.y,u.z));
        }
    }
    if(throwProbe && ctx.rdi && ctx.rbx && ctx.r15==ctx.rdi+0x1a0) {
        const auto start=throwStart.load();
        const auto elapsed=GetTickCount64()-start;
        if(start && elapsed<1800) {
            Matrix4 model{},socket{};
            uintptr_t shooter{},soldier{},weapon{},player{};
            memcpy(&shooter,reinterpret_cast<void*>(ctx.rbx),sizeof(shooter));
            if(LocalWeaponPoses(model,socket,soldier,weapon,&player) && (shooter==player || shooter==soldier)){
                Vec4 v{};
                memcpy(&v,reinterpret_cast<void*>(ctx.rdi+0x1a0),sizeof(v));
                Logging::Log(std::format("[Throw] Local projectile +{}ms velocity=({:.2f},{:.2f},{:.2f})",elapsed,v.x,v.y,v.z));
            }
        }
    }
    EffectGrip grip{};
    {
        std::unique_lock lock(gripLock,std::try_to_lock);
        if(!lock||!effectGrip.weapon||GetTickCount64()-effectGrip.at>80)return;
        grip=effectGrip;
    }
    // Only on the descriptor branch, immediately after the three instance
    // fields have been initialized. Never change shared weapon or shot data.
    if(!ctx.rdi||!ctx.rbx||ctx.r15!=ctx.rdi+0x1a0)return;
    auto field=[&](uintptr_t offset){return reinterpret_cast<void*>(ctx.rdi+offset);};
    Vec4 start{},tip{},velocity{};
    memcpy(&start,field(0x1e0),sizeof(start));
    memcpy(&tip,field(0x210),sizeof(tip));
    memcpy(&velocity,field(0x1a0),sizeof(velocity));
    if(!(PositionError(tip,grip.world.o)<16.f))return;
    Matrix4 model{},socket{};
    uintptr_t soldier{},weapon{},player{},shooter{};
    if(!LocalWeaponPoses(model,socket,soldier,weapon,&player)||weapon!=grip.weapon||
       !LocalShotOrigin(boreProfile.load(),PositionError(tip,socket.o),PositionError(start,socket.o)))return;
#ifdef BF2VR_DIAGNOSTICS
    ++nearbyShots;
#endif
    memcpy(&shooter,reinterpret_cast<void*>(ctx.rbx),sizeof(shooter));
    if(shooter!=player && shooter!=soldier)return;
#ifdef BF2VR_DIAGNOSTICS
    ++ownedShots;
    if(auto sent=fireSent.exchange(0)){
        const auto elapsed=GetTickCount64()-sent;
        if(elapsed<2000)firstShotMs=elapsed+1;
    }
#endif
    DWORD pid{};
    GetWindowThreadProcessId(GetForegroundWindow(),&pid);
    if(pid!=GetCurrentProcessId()||!(PositionError(start,tip)<4.f))return;
    WeaponPlacement placement{};
    Vec4 next{};
#ifdef BF2VR_DIAGNOSTICS
    const float speed=std::sqrt(velocity.x*velocity.x+velocity.y*velocity.y+velocity.z*velocity.z);
    if(speed>=0 && speed<100000)observedSpeed=unsigned(speed+.5f);
#endif
    const auto shotProfile=boreProfile.load();
    if(!PlaceWeapon(grip.world,model,socket,placement)||
       !RedirectRifle(socket,placement.muzzle,velocity,next,shotProfile))return;
#ifdef BF2VR_DIAGNOSTICS
    if(GetAsyncKeyState(VK_F6)&0x8000){++baselineShots;return;}
#endif
    const auto& o=placement.muzzle.o;
    if(!(PositionError(o,tip)<16.f))return;
    start={o.x,o.y,o.z,start.w};
    tip={o.x,o.y,o.z,tip.w};
    memcpy(field(0x1e0),&start,sizeof(start));
    memcpy(field(0x210),&tip,sizeof(tip));
    memcpy(field(0x1a0),&next,sizeof(next));
    if(abilityProbe && IsAssaultAbility(shotProfile)){
        static thread_local ULONGLONG lastShotLog{};
        const auto now=GetTickCount64();
        if(now-lastShotLog>300){
            lastShotLog=now;
            Logging::Log(std::format("[AbilityAim] redirected profile={}",shotProfile));
        }
    }
    {
        std::lock_guard guard(gripLock);
        lastShot={weapon,GetTickCount64()};
        coolingWindow.Shot(weapon,lastShot.time);
    }
#ifdef BF2VR_DIAGNOSTICS
    ++FlashTrace::shots;
    ++aimedShots;
#endif
}
// Queue processing and its nested emitter calls are synchronous on the
// same worker. Require the exact packet and expire it on constructor return.
SafetyHookMid emitterProbe,createdProbe;
struct ActiveEffect { uintptr_t packet{}; DispatchSample sample{}; };
thread_local ActiveEffect activeEffect{};
#ifdef BF2VR_DIAGNOSTICS
struct EffectResult {
    unsigned created{},empty{},attached{},emitters{},native{},shifted{},other{},components{},paramUpdates{},poseUpdates{};
};
EffectResult results[2][2]{};
#endif
template<class T> bool ReadFx(uintptr_t address,T& value){
    return address && ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(address),&value,sizeof(value),nullptr);
}
#ifdef BF2VR_DIAGNOSTICS
void ObserveEmitter(safetyhook::Context& ctx){
    if(!Runtime::enabled||!activeEffect.packet||ctx.r15!=activeEffect.packet||
       ctx.r8+0x10!=ctx.rbp)return;
    Vec4 position{};
    if(!ReadFx(ctx.r8+0x180,position))return;
    const auto& sample=activeEffect.sample;
    std::lock_guard guard(dispatchLock);
    auto& c=results[sample.flash][sample.shifted];
    ++c.emitters;
    if(PositionError(position,sample.native)<.0001f)++c.native;
    else if(PositionError(position,sample.requested)<.0001f)++c.shifted;
    else ++c.other;
}
#endif
// Observe the shared effect update inputs before per-component dispatch.
SafetyHookMid particlePoseProbe,particleParamProbe;
struct ParticleLink { uintptr_t object{},handle{}; DispatchSample shot{}; };
ParticleLink particleLinks[128]{};
unsigned nextParticle{};
#ifdef BF2VR_DIAGNOSTICS
struct HandlerRecord {uintptr_t pose{},params{};unsigned count{};};
HandlerRecord handlers[16]{};
struct ParticleStats { unsigned linked{},pose{},combined{},parameters{},nearNative{},nearShift{},other{},missing{}; };
ParticleStats particleStats[2][2]{};
#endif
void TrackParticle(uintptr_t object,uintptr_t handle,const DispatchSample& shot){
    std::lock_guard guard(dispatchLock);
    for(auto& item:particleLinks)if(item.object==object)item={};
    particleLinks[nextParticle++%128]={object,handle,shot};
#ifdef BF2VR_DIAGNOSTICS
    ++particleStats[shot.flash][shot.shifted].linked;
#endif
}
void CheckParticle(safetyhook::Context& ctx,bool pose){
    if(!Runtime::enabled)return;
    const auto object=pose?ctx.rdx:ctx.rax;
    if(!object)return;
    const auto now=GetTickCount64();
    DispatchSample shot{};
    {
        std::lock_guard guard(dispatchLock);
        for(const auto& item:particleLinks){
            if(item.object!=object || now-item.shot.time>500)continue;
            uintptr_t handle{};
            if(ReadFx(object,handle)&&handle==item.handle)shot=item.shot;
            break;
        }
    }
    if(!shot.asset)return;
    // The bolt position can be far from its muzzle after one simulation
    // tick. Translate the whole trajectory once, keeping travel unchanged.
    if(pose && shot.shifted && (shot.parts&1)){
        alignas(16) static thread_local Matrix4 moved{};
        if(ReadFx(ctx.r8,moved)){
            if(Runtime::desktopAuditOnly)moved.o=OffsetEffect(moved.o,shot.delta);
            else if(shot.flash){
                moved.o=shot.requested;
                EffectGrip latest{};
                {
                    std::lock_guard lock(gripLock);
                    latest=FlashPoseLocked();
                }
                if(shot.weapon && latest.weapon==shot.weapon && latest.at>=shot.time &&
                   GetTickCount64()-latest.at<=80 && now-shot.time<=120 &&
                   FollowFlash(latest.world,shot.gripToFlash,moved)){
#ifdef BF2VR_DIAGNOSTICS
                    AdvanceFlash(latest,shot.gripToFlash,moved.o);
                    ++flashFollow;
#endif
                }
#ifdef BF2VR_DIAGNOSTICS
                else ++flashFallback;
#endif
            }
            else moved=ComposeRigid(shot.motion,moved);
            ctx.r8=reinterpret_cast<uintptr_t>(&moved);
        }
    }
#ifdef BF2VR_DIAGNOSTICS
    Vec4 value{};
    bool found=false,combined=false;
    if(pose){
        uintptr_t offset{};
        combined=ReadFx(object+0x30,offset)&&offset;
        found=ReadFx(ctx.r8+0x30,value);
    }else{
        // The copied parameter list contains up to eight keys and byte
        // offsets into a packed payload. Ignore scalars such as bolt speed.
        struct Params { uintptr_t keys[8]; unsigned char count,offsets[8],size; };
        Params block{};
        const auto list=ctx.r15;
        float closest=1.f;
        if(ReadFx(list,block)&&block.count<=8){
            for(unsigned i=0;i<block.count;++i){
                const unsigned start=block.offsets[i];
                if(start+sizeof(Vec4)>block.size || start%16)continue;
                Vec4 v{};
                if(!ReadFx(list+0x50+start,v))continue;
                const float a=PositionError(v,shot.native),b=PositionError(v,shot.requested);
                const float d=a<b?a:b;
                if(d<closest){closest=d;value=v;found=true;}
            }
        }
    }
    std::lock_guard guard(dispatchLock);
    auto& stats=particleStats[shot.flash][shot.shifted];
    if(pose)++stats.pose;else ++stats.parameters;
    if(combined)++stats.combined;
    if(!found)++stats.missing;
    else if(PositionError(value,shot.native)<.0225f)++stats.nearNative;
    else if(PositionError(value,shot.requested)<.0225f)++stats.nearShift;
    else ++stats.other;
#endif
}
#ifdef BF2VR_DIAGNOSTICS
SafetyHookMid componentParams;
std::atomic<unsigned> movedParams{};
void OffsetParameters(safetyhook::Context& ctx){
    if(!Runtime::enabled||!ctx.rcx||!ctx.rdx)return;
    DispatchSample shot{};
    const auto now=GetTickCount64();
    {
        std::lock_guard guard(dispatchLock);
        for(const auto& item:particleLinks){
            if(!item.object||!item.shot.shifted||!(item.shot.parts&2)||item.shot.flash||now-item.shot.time>500)continue;
            const auto first=item.object+0x48;
            if(ctx.rcx<first||ctx.rcx-first>=128*32||(ctx.rcx-first)%32)continue;
            unsigned count{};uintptr_t handle{};
            if(ReadFx(item.object,handle)&&handle==item.handle&&ReadFx(item.object+0x3c,count)&&
               count<=128 && ctx.rcx-first<count*32){shot=item.shot;break;}
        }
    }
    if(!shot.asset)return;
    alignas(16) static thread_local unsigned char copy[0x150]{};
    const auto read=[&](unsigned n){return ReadProcessMemory(GetCurrentProcess(),
        reinterpret_cast<const void*>(ctx.rdx),copy,n,nullptr)!=0;};
    if(!read(0x50)||copy[0x40]>8||!copy[0x49])return;
    const unsigned size=copy[0x49];
    if(!read(0x50+((size+15)&~15u))||copy[0x49]!=size||copy[0x40]>8)return;
    bool changed=false;
    for(unsigned i=0;i<copy[0x40];++i){
        const unsigned start=copy[0x41+i];
        if(start%16 || start+16>size)continue;
        Vec4 v{};
        memcpy(&v,copy+0x50+start,sizeof(v));
        if(!(PositionError(v,shot.native)<.0225f))continue;
        v=Runtime::desktopAuditOnly?OffsetEffect(v,shot.delta):EffectPoint(shot.motion,v);
        memcpy(copy+0x50+start,&v,sizeof(v));
        changed=true;
    }
    if(changed){ctx.rdx=reinterpret_cast<uintptr_t>(copy);++movedParams;}
}
void ParticleParameters(safetyhook::Context& ctx){CheckParticle(ctx,false);}
#endif
void ParticlePose(safetyhook::Context& ctx){CheckParticle(ctx,true);}
void ObserveCreated(safetyhook::Context& ctx){
    if(!activeEffect.packet||activeEffect.packet!=ctx.rdi)return;
    auto sample=activeEffect.sample;
    activeEffect={};
    if(!Runtime::enabled)return;
    unsigned count{};
#ifdef BF2VR_DIAGNOSTICS
    uintptr_t attachment{};
    unsigned pose{},parameters{};
#endif
    if(ctx.r12 && ReadFx(ctx.r12+0x3c,count) && count<=128){
        TrackParticle(ctx.r12,ctx.r14,sample);
#ifdef BF2VR_DIAGNOSTICS
        ReadFx(ctx.r12+0x30,attachment);
        const auto noop=GameAddress(0x14016d9c0);
        for(unsigned i=0;i<count;++i){
            uintptr_t table{},methods[2]{};
            if(!ReadFx(ctx.r12+0x48+32*i,table)||!table||!ReadFx(table+0x28,methods))continue;
            const auto base=GameAddress(0x140000000);
            if(methods[0]-base<0x2c00000 && methods[1]-base<0x2c00000){
                std::lock_guard guard(dispatchLock);
                for(auto& h:handlers)if(!h.count||(h.pose==methods[0]-base&&h.params==methods[1]-base)){
                    h.pose=methods[0]-base;h.params=methods[1]-base;++h.count;break;
                }
            }
            if(methods[0] && methods[0]!=noop)++pose;
            if(methods[1] && methods[1]!=noop)++parameters;
        }
    }else count=0;
    std::lock_guard guard(dispatchLock);
    auto& c=results[sample.flash][sample.shifted];
    if(ctx.r12)++c.created;else ++c.empty;
    if(attachment)++c.attached;
    c.components+=count;c.poseUpdates+=pose;c.paramUpdates+=parameters;
#else
    }
#endif
}
void ObserveDispatch(safetyhook::Context& ctx){
    const auto packetAddress=ctx.rdx;
    activeEffect={};
    if(!Runtime::enabled||!packetAddress)return;
    struct Packet { unsigned char prefix[0x90]; Vec4 origin,secondary; unsigned char gap[0x30]; uintptr_t asset; };
    static_assert(offsetof(Packet,asset)==0xe0);
    Packet packet{};
    if(!ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(packetAddress),&packet,sizeof(packet),nullptr))return;
    const auto now=GetTickCount64();
    std::lock_guard guard(dispatchLock);
    DispatchSample* best=nullptr;
    float error=.000001f;
    for(auto& sample:pending){
        if(!sample.asset||sample.asset!=packet.asset||now-sample.time>500)continue;
        const float a=PositionError(packet.origin,sample.native),b=PositionError(packet.origin,sample.requested);
        const float d=sample.shifted?b:a;
        if(d<error){error=d;best=&sample;}
    }
    if(!best)return;
#ifdef BF2VR_DIAGNOSTICS
    auto& c=dispatchCounts[best->flash?0:1];
    ++c.seen;
    if(!best->shifted)++c.baseline;
    else{
        if(PositionError(packet.origin,best->requested)<.0001f)++c.shifted;
        else if(PositionError(packet.origin,best->native)<.0001f)++c.original;
        else ++c.other;
        if(PositionError(packet.secondary,best->requested)<.0001f)++c.secondary;
        if(PositionError(packet.secondary,packet.origin)>.0001f)++c.separate;
    }
#endif
    activeEffect={packetAddress,*best};
    best->asset=0;
}
void ObserveVisualSpawn(safetyhook::Context& ctx) {
    if(!Runtime::enabled)return;
    EffectGrip grip{};
    const bool desktop=Runtime::desktopAuditOnly;
    if(!desktop){
        if(!vrFxReady)return;
        std::unique_lock lock(gripLock,std::try_to_lock);
        if(!lock||!effectGrip.weapon||GetTickCount64()-effectGrip.at>80)return;
        grip=FlashPoseLocked();
    }
#ifdef BF2VR_DIAGNOSTICS
    ++visualCalls;
#endif
    auto copy=[](uintptr_t src,auto& dst) {
        return src && ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(src),&dst,sizeof(dst),nullptr);
    };
    VisualEvent event{};
    uintptr_t name{};
    const auto profile=boreProfile.load();
    const bool inspectAbility=abilityProbe && IsAssaultAbility(profile);
    if(!desktop
#ifdef BF2VR_DIAGNOSTICS
        && !auditOtherEffects.load()
#endif
    ){
        uintptr_t caller{};
        if(!copy(ctx.rsp,caller)||(caller!=GameAddress(0x14187f556)&&caller!=GameAddress(0x1419c4339) &&
           !(IsAssaultAbility(profile) && caller==GameAddress(0x1406cd3c9))))return;
    }
    if(!ctx.rdx || !ctx.r9 || !copy(ctx.rdx+0x18,name) || !copy(name,event.asset) ||
       _strnicmp(event.asset,"FX/",3)!=0 || !copy(ctx.r9,event.pose))return;
    event.asset[143]=0;
    if(!copy(ctx.rsp,event.caller))return;
    const auto base=GameAddress(0x140000000);
    if(event.caller<base || event.caller-base>=0x2c00000)return;
    event.caller-=base;
    event.time=GetTickCount64();
#ifdef BF2VR_DIAGNOSTICS
    event.cooling=CoolingAsset(event.asset);
#endif
    // Compare the live local weapon socket at spawn time,
    // not the later sample taken when the logger drains its batch.
    const bool gadget=event.caller==0x6cd3c9 && GadgetFlash(profile,event.asset);
    const bool flash=gadget || (event.caller==0x187f556 && BlasterFlash(event.asset));
    if(inspectAbility && !gadget && event.caller!=0x187f556 && event.caller!=0x19c4339)return;
    const bool bolt=event.caller==0x19c4339 && (BlasterColor(event.asset,false)>=0 ||
        (boreProfile==25308 && !strcmp(event.asset,"FX/Weapons/Trails/FX_Weapon_Trails_NT242")));
    if(inspectAbility && event.caller!=0x187f556 && event.caller!=0x19c4339)return;
    if((flash||bolt) && ValidRigid(event.pose) && (!desktop || (GetAsyncKeyState(VK_LBUTTON)&0x8000))){
        Matrix4 model{},socket{};
        uintptr_t owner{},equipped{};
        DWORD pid{};
        GetWindowThreadProcessId(GetForegroundWindow(),&pid);
        if(pid==GetCurrentProcessId() && LocalWeaponPoses(model,socket,owner,equipped) && ValidRigid(socket)){
            const auto local=ComposeRigid(InverseRigid(socket),event.pose);
            const auto& o=local.o;
            const float limit=flash?.015f:.065f;
            event.eligible=gadget?(FlashSocketMatch(local) && PositionError(socket.o,event.pose.o)<.015f*.015f):flash?FlashSocketMatch(local):
                local.z.y<-.97f && o.x*o.x+o.y*o.y+o.z*o.z<limit*limit;
#ifdef BF2VR_DIAGNOSTICS
            if(flash && PositionError(socket.o,event.pose.o)<.25f){
                event.flashLocal=o;event.flashLocal.w=local.z.y;event.measuredFlash=true;
            }
#endif
            if(event.eligible){
                Matrix4 motion{};
                Vec4 delta{};
                auto target=event.pose.o;
                Matrix4 gripToFlash{};
#ifdef BF2VR_DIAGNOSTICS
                if(desktop){
                    event.shifted=(GetAsyncKeyState(flash?VK_F5:VK_F6)&0x8000)!=0;
                    if(event.shifted)delta={.45f*socket.x.x,.45f*socket.x.y,.45f*socket.x.z,0};
                }else
#endif
                {
                    WeaponPlacement placement{};
                    if(grip.weapon!=equipped||!PlaceWeapon(grip.world,model,socket,placement))return;

                    // Freeze this rigid mapping at firing time. Subsequent hand
                    // movement must not steer a bolt already in flight.
                    motion=ComposeRigid(placement.muzzle,InverseRigid(socket));
                    if(!ValidRigid(motion)||PositionError(socket.o,placement.muzzle.o)>16.f)return;
                    // Projectile already carries its final trajectory. The flash is
                    // spawned separately from the original animation socket.
#ifdef BF2VR_DIAGNOSTICS
                    event.shifted=flash && flashSelection.enabled() && aimReady && TrackShotEffect(previewMode.load(),true)
                        && !((GetAsyncKeyState(VK_F5)|GetAsyncKeyState(VK_F6))&0x8000);
                    if(flash && !event.shifted)++originalFlash;
#else
                    event.shifted=flash && flashSelection.enabled() && aimReady;
                    if(!event.shifted)return;
#endif
                }
                if(event.shifted && (event.parts&1)){
                    alignas(16) static thread_local Matrix4 spawn{};
                    spawn=event.pose;
                    if(desktop)spawn.o=OffsetEffect(spawn.o,delta);
                    else spawn=ComposeRigid(motion,event.pose);
                    if(!desktop && flash){
                        const float extension=FlashExtension(boreProfile.load(),o.z);
                        spawn.o=EffectPoint(motion,EffectPoint(socket,{0,0,extension,1}));
                        gripToFlash=ComposeRigid(InverseRigid(grip.world),spawn);
#ifdef BF2VR_DIAGNOSTICS
                        AdvanceFlash(grip,gripToFlash,spawn.o);
#endif
                        {
                            std::lock_guard guard(gripLock);
                            colorSample={equipped,event.time};
                            flashOrigin=spawn.o;
                            flashExtension=extension;
                            clusterFlash=strstr(event.asset,"ClusterShot_Muzz")!=nullptr;
                            trailColor=(std::max)(0,BlasterColor(event.asset,true));
                        }
                        // FreeFlash only handles the rifle caller's stack descriptor.
                        if(gadget && inspectAbility){
                            static std::atomic_uint samples[2]{};
                            if(samples[profile==30225].fetch_add(1)<6){
                                void* frames[28]{};
                                auto n=CaptureStackBackTrace(0,28,frames,nullptr);
                                std::string calls;
                                for(unsigned i=0;i<n;++i){
                                    const auto offset=reinterpret_cast<uintptr_t>(frames[i])-base;
                                    if(offset<0x2c00000)calls+=std::format(" {:x}",offset);
                                }
                                Logging::Log(std::format("[GadgetFlash] moved profile={} callers={}",profile,calls));
                            }
                        }
                        if(!gadget && flashSelection.enabled())pendingFlash={ctx.rcx,ctx.rdx,event.time};
                    }
                    target=spawn.o;
                    ctx.r9=reinterpret_cast<uintptr_t>(&spawn);
                }
                std::lock_guard guard(dispatchLock);
                pending[pendingIndex++%64]={ctx.rdx,event.time,event.pose.o,target,flash,event.shifted,delta,motion,event.parts,grip.weapon,gripToFlash};
            }
        }
    }
#ifdef BF2VR_DIAGNOSTICS
    const uintptr_t values[]={ctx.rsi,ctx.rdi,ctx.rbx,ctx.r12,ctx.r13,ctx.r14,ctx.r15,ctx.r8};
    std::copy_n(values,8,event.registers);
    // Only swap buffer indices under this lock. No logging or game reads inside.
    std::lock_guard guard(visualLock);
    auto& dest=visualBuffers[writing];
    if(dest.count>=(event.cooling?visualCapacity:visualCapacity-128)){++visualDropped;return;}
    dest.events[dest.count++]=event;
#endif
}
}
// Only the short visual is attached to the current per-eye weapon.
bool BF2Service::CoolingActive(uintptr_t weapon){
    std::lock_guard guard(gripLock);
    return coolingWindow.Active(weapon,GetTickCount64());
}
bool BF2Service::VentPose(uintptr_t weapon,const Matrix4& grip,Matrix4& source,Matrix4& target){
    Matrix4 model{};uintptr_t equipped{};
    if(!WeaponPoses(model,source,equipped)||equipped!=weapon)return false;
    std::lock_guard lock(Runtime::mutex);
    WeaponPlacement placement{};
    if(!HasCurrentHudProjection()||!ValidRigid(hudEye)||
       !PlaceWeapon(ComposeRigid(hudEye,grip),model,source,placement))return false;
    target=placement.muzzle;
    return ValidRigid(target)&&PositionError(source.o,target.o)<16.f;
}
bool BF2Service::FlashTarget(uintptr_t weapon,Vec4 origin,Vec4& target,Vec4& spawn,const Vec4* ahead,Vec4* clusterTip,bool measured,bool ring,unsigned* mode){
    std::lock_guard lock(Runtime::mutex);
    if(!HasCurrentHudProjection()||!ValidRigid(hudEye))return false;
    std::lock_guard guard(gripLock);
    const auto now=GetTickCount64();
    const bool standalone=ring && clusterFlash && boreProfile.load()==23106;
    const auto limit=standalone?220u:120u;
    if(!weapon||weapon!=lastShot.weapon||weapon!=colorSample.weapon||
       now-lastShot.time>limit||now-colorSample.time>limit)return false;
    if(mode)*mode=clusterFlash && boreProfile.load()==23106?3u:0u;
    spawn=flashOrigin;
    const auto basePoint=origin;
    if(ahead && flashExtension!=0 && !measured){
        const float scale=flashExtension/.20f;
        origin.x+=(ahead->x-origin.x)*scale;
        origin.y+=(ahead->y-origin.y)*scale;
        origin.z+=(ahead->z-origin.z)*scale;
    }
    target=EffectPoint(hudEye,origin);
    if(clusterTip && ahead){
        *clusterTip=EffectPoint(hudEye,{origin.x+(ahead->x-basePoint.x),origin.y+(ahead->y-basePoint.y),
            origin.z+(ahead->z-basePoint.z),1});
        clusterTip->w=clusterFlash?1.f:0.f;
    }
    return true;
}
bool BF2Service::ShotVisible(uintptr_t weapon,int& color){
    std::lock_guard guard(gripLock);
    color=(colorSample.weapon==weapon && GetTickCount64()-colorSample.time<250)?trailColor:0;
    return weapon && weapon==lastShot.weapon && GetTickCount64()-lastShot.time<=55;
}
// Predict the upcoming eye using the last native camera. Never commit
// this preview to camera history or to the projectile simulation.
void BF2Service::PrepareFlashGrip(uintptr_t weapon,const Matrix4& grip){
    if(!aimReady)return;
    std::lock_guard lock(Runtime::mutex);
    EffectGrip next{};
    Matrix4 eye{};
    if(weapon && hudCameraValid && ValidRigid(grip) &&
       cameraAnchor.PreviewEye(viewMatrix,headCenterMatrix,eye,Runtime::worldUnitsPerMeter.load()))
        next={weapon,ComposeRigid(eye,grip),GetTickCount64()};
    std::lock_guard guard(gripLock);
    // Count one sample per OpenXR pose pair, never the stereo baseline.
    static EffectGrip current{},prior{};
    static XrTime stamp{},priorStamp{};
    const auto time=OpenXRService::xrFrameState.predictedDisplayTime;
    if(!next.weapon||next.weapon!=current.weapon||time<stamp||next.at-current.at>80){
        prior={};priorStamp=0;
    }else if(time>stamp){
        prior=current;priorStamp=stamp;
    }
    if(next.weapon && prior.weapon==next.weapon && time>priorStamp){
        next.previous=prior.world;
        next.dt=float(time-priorStamp)*1e-9f;
    }
    current=next;stamp=time;
    if(!weapon)effectGrip={};
    flashGrip=next;
}
void BF2Service::PublishEffectGrip(uintptr_t weapon,const Matrix4& grip){
    if(!aimReady)return;
    std::lock_guard lock(Runtime::mutex);
    EffectGrip next{};
    if(weapon && HasCurrentHudProjection() && ValidRigid(grip) && ValidRigid(hudEye))
        next={weapon,ComposeRigid(hudEye,grip),GetTickCount64()};
    std::lock_guard guard(gripLock);
    if(next.weapon && next.weapon==flashGrip.weapon){
        next.previous=flashGrip.previous;next.dt=flashGrip.dt;
    }
    effectGrip=next;flashGrip={};
}
void BF2Service::StartWeaponEffects() {
    auto install=[](SafetyHookMid& target,uintptr_t address,auto callback,const auto& signature){
        unsigned char bytes[20]{};
        if(!ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(address),bytes,sizeof(bytes),nullptr)
           ||memcmp(bytes,signature,sizeof(bytes)))return;
        auto result=safetyhook::MidHook::create(reinterpret_cast<void*>(address),callback);
        if(result)target=std::move(*result);
    };
    // Aiming must remain available even when optional visual probes fail.
    if(!Runtime::desktopAuditOnly){
        constexpr unsigned char shotSig[]={0x8b,0x43,0x68,0x89,0x87,0xf4,0x01,0x00,0x00,0x8b,0x43,0x6c,0x89,0x87,0x08,0x03,0x00,0x00,0x44,0x0f};
        install(rifleInit,GameAddress(0x141876dc4),AimRifle,shotSig);
#ifdef BF2VR_DIAGNOSTICS
        Logging::Log(std::format("[AIM] Rifle init={} | hold F6 for native shots",rifleInit.enabled()));
#endif
        aimReady=rifleInit.enabled();
#ifdef BF2VR_DIAGNOSTICS
        constexpr unsigned char gate[]={0x48,0x85,0xd2,0x0f,0x84,0x82,0,0,0};
        constexpr unsigned char body[]={0x48,0x8b,0x86,0x98,0x02,0,0,0x48,0x8b,0x48,0x08,0x48,0x8b,0x41,0x40,0x48,0x8b,0x88,0x80,0};
        constexpr unsigned char skip[]={0x33,0xc0,0x48,0x89,0x44,0x24,0x48,0x48,0x85,0xc0,0x74,0x58};
        auto matches=[](uintptr_t address,const auto& expected){
            unsigned char actual[sizeof(expected)]{};
            return ReadFx(address,actual)&&!memcmp(actual,expected,sizeof(actual));
        };
        if(matches(GameAddress(0x14187f51f),gate)&&matches(GameAddress(0x14187f5aa),skip))
            install(comparisonHook,GameAddress(0x14187f528),CompareFlash,body);
        Logging::Log(std::format("[FLASH_DRAW] paired capture={}",comparisonHook.enabled()));
#endif
        // The store and two argument loads span 20 bytes without a relative
        // instruction. Both short and long hook forms end before the call.
        constexpr unsigned char attach[]={0x44,0x0f,0x29,0xad,0x40,0x02,0,0,
            0x48,0x8d,0x54,0x24,0x50,0x48,0x8d,0x8d,0xb0,0x01,0,0,
            0xe8,0xd2,0x20,0xee,0xff,0x4c,0x8d,0x85,0x70,0x01,0,0,0x48,0x8d,0x54,0x24,0x48};
        const auto address=GameAddress(0x14187f565);
        unsigned char bytes[sizeof(attach)]{};
        if(!ReadFx(address,bytes)||memcmp(bytes,attach,sizeof(bytes))){
            Logging::Log("[FLASH] Attachment signature unavailable or changed, retaining native placement");
        }else{
            auto result=safetyhook::MidHook::create(reinterpret_cast<void*>(address),FreeFlash);
            if(result)flashSelection=std::move(*result);
            else{
                const auto& error=result.error();
                Logging::Log(std::format("[FLASH] Attachment failed category={} detail={}",int(error.type),
                    error.type==safetyhook::MidHook::Error::BAD_INLINE_HOOK ? int(error.inline_hook_error.type) : -1));
            }
        }
#ifdef BF2VR_DIAGNOSTICS
        Logging::Log(std::format("[FLASH] native independent={} | F5 original placement",flashSelection.enabled()));
#endif
    }
    // Visual effect creation copies the spawn transform from argument four.
    // F5/F6 select a visual offset only during local desktop fire.
    const auto site=GameAddress(0x14091b120);
    constexpr unsigned char expected[]={0x41,0x0f,0x10,0x01,0x48,0x8d,0x41,0x68,0x0f,0x11,0x01,0x45,0x33,0xc0,0x41,0x0f,0x10,0x49,0x10};
    unsigned char actual[sizeof(expected)]{};
    if(!ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(site),actual,sizeof(actual),nullptr) ||
       memcmp(actual,expected,sizeof(actual))){Logging::Log("[FX] Visual creation signature mismatch");return;}
    auto hook=safetyhook::MidHook::create(reinterpret_cast<void*>(site),ObserveVisualSpawn);
    if(!hook){Logging::Log("[FX] Visual observer unavailable");return;}
    visualSpawnHook=std::move(*hook);
    // Both queue consumers receive the packet as their second argument.
    constexpr unsigned char dispatchSig0[]={0x40,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8d,0xac,0x24,0x80,0xdd,0xff,0xff};
    install(dispatchProbe[0],GameAddress(0x1409086c0),ObserveDispatch,dispatchSig0);
    constexpr unsigned char dispatchSig1[]={0x40,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8d,0xac,0x24,0x10,0xd9,0xff,0xff};
    install(dispatchProbe[1],GameAddress(0x140907500),ObserveDispatch,dispatchSig1);
#ifdef BF2VR_DIAGNOSTICS
    constexpr unsigned char emitterSig[]={0x48,0x89,0x54,0x24,0x10,0x53,0x48,0x83,0xec,0x30,0x48,0xc7,0x44,0x24,0x20,0xfe,0xff,0xff,0xff,0x48};
    install(emitterProbe,GameAddress(0x140a59470),ObserveEmitter,emitterSig);
#endif
    constexpr unsigned char createdSig[]={0x33,0xdb,0x48,0x8b,0x4f,0x10,0x48,0x2b,0x4f,0x8,0x49,0xbf,0xab,0xaa,0xaa,0xaa,0xaa,0xaa,0xaa,0x2a};
    install(createdProbe,GameAddress(0x140910517),ObserveCreated,createdSig);
    constexpr unsigned char particlePoseSig[]={0x48,0x8b,0xc4,0x57,0x48,0x83,0xec,0x70,0x48,0xc7,0x40,0xa8,0xfe,0xff,0xff,0xff,0x48,0x89,0x58,0x8};
    install(particlePoseProbe,GameAddress(0x140910ae0),ParticlePose,particlePoseSig);
#ifdef BF2VR_DIAGNOSTICS
    constexpr unsigned char particleParamSig[]={0x48,0x8d,0x58,0x48,0x8b,0x78,0x3c,0xc1,0xe7,0x5,0x48,0x3,0xfb,0x48,0x3b,0xdf,0x74,0x1c,0xf,0x1f};
    install(particleParamProbe,GameAddress(0x1409106c7),ParticleParameters,particleParamSig);
    constexpr unsigned char componentSig[]={0x40,0x57,0x48,0x81,0xec,0xd0,0x2,0x0,0x0,0x48,0xc7,0x44,0x24,0x20,0xfe,0xff,0xff,0xff,0x48,0x89};
    install(componentParams,GameAddress(0x140914b30),OffsetParameters,componentSig);
    Logging::Log(std::format("[FX] Component parameters={}",componentParams.enabled()));
    Logging::Log(std::format("[FX] Particle pose={} parameters={}",particlePoseProbe.enabled(),particleParamProbe.enabled()));
    Logging::Log(std::format("[FX] Emitter={} result={}",emitterProbe.enabled(),createdProbe.enabled()));
    Logging::Log(std::format("[FX] Dispatch observers={}/{}",dispatchProbe[0].enabled(),dispatchProbe[1].enabled()));
#endif
    if(!Runtime::desktopAuditOnly){
        vrFxReady=
#ifdef BF2VR_DIAGNOSTICS
            componentParams.enabled()&&particleParamProbe.enabled()&&
#endif
            particlePoseProbe.enabled()&&
            createdProbe.enabled()&&dispatchProbe[0].enabled()&&dispatchProbe[1].enabled()&&visualSpawnHook.enabled();
        if(!vrFxReady)Logging::Log("[FX] Weapon effects unavailable");
        return;
    }
#ifdef BF2VR_DIAGNOSTICS
    Logging::Log("[FX] Desktop visibility test: hold F5 to shift flash, F6 to shift bolt");
    Logging::Log(std::format("[FX] Desktop visual spawn observer={}",visualSpawnHook.enabled()));
#endif
}
#ifdef BF2VR_DIAGNOSTICS
void BF2Service::ReportEffects(const std::filesystem::path& folder) {
    FlashTrace::Save(folder);
    if(aimReady && !Runtime::desktopAuditOnly){
        const auto replaced=replacedFlash.exchange(0),original=originalFlash.exchange(0);
        const auto followed=flashFollow.exchange(0),fallback=flashFallback.exchange(0);
        const auto early=earlyFlash.exchange(0);
        if(replaced||original||followed||fallback)Logging::Log(std::format(
            "[FLASH] detached={} original={} live_pose={} spawn_pose={} early_reads={} predicted={}",replaced,original,followed,fallback,early,advancedFlash.exchange(0)));
        if(auto t=firstShotMs.exchange(0))
            Logging::Log(std::format("[AIM] trigger_to_input_ms={} input_to_projectile_ms={}",dispatchMs.load(),t-1));
        int mm{};char extra{};
        std::ifstream bore(folder/L"BoreHeightMm.txt");
        if((bore>>mm)&&mm>=-60&&mm<=60&&!(bore>>extra)&&boreMm.exchange(mm)!=mm)
            Logging::Log(std::format("[AIM] vertical bore offset={} mm",mm));
        const unsigned profile=boreProfile.load();
        char residue{};int height{},length{};
        std::ifstream trim(folder/("Bore-"+std::to_string(profile)+".txt"));
        uint64_t setting{};
        if(profile && (trim>>height>>length) && !(trim>>residue) &&
           height>=-60 && height<=60 && length>=-150 && length<=400)
            setting=PackBore(profile,height,length);
        if(boreTrim.exchange(setting)!=setting)
            Logging::Log(std::format("[BORE] profile={} trim={} height={} length={}",profile,setting!=0,height,length));
        if(auto speed=observedSpeed.exchange(0))
        {
            Matrix4 model{},socket{};uintptr_t weapon{};
            if(WeaponPoses(model,socket,weapon)&&ValidRigid(model)&&ValidRigid(socket)){
                const auto local=ComposeRigid(InverseRigid(model),socket);
                Logging::Log(std::format("[BORE] profile={} xyz_mm={:.1f},{:.1f},{:.1f} axis={:.4f},{:.4f},{:.4f}",
                    profile,1000*local.o.x,1000*local.o.y,1000*local.o.z,local.z.x,local.z.y,local.z.z));
            }
            Logging::Log(std::format("[BOLT] speed={} rejected={}",speed,rejectedVelocity.exchange(0)));
        }
        if(auto calls=initCalls.exchange(0))
            Logging::Log(std::format("[AIM] init={} nearby={} owned={} redirected={} baseline={}",
                calls,nearbyShots.exchange(0),ownedShots.exchange(0),aimedShots.exchange(0),baselineShots.exchange(0)));
        // Optional, bounded broad capture for a second emitter outside the
        // two previously identified paths. Never redirect unrelated assets.
        static ULONGLONG until{};
        if(DeleteFileW((folder/L"NearbyEffects.flag").c_str()))until=GetTickCount64()+15000;
        const bool audit=GetTickCount64()<until;
        if(auditOtherEffects.exchange(audit)!=audit)
            Logging::Log(std::format("[FX_MODE] Nearby capture={}",audit));
        unsigned mode{};char trailing{};
        std::ifstream input(folder/L"EffectPreview.txt");
        if((input>>mode)&&mode<=3 && !(input>>trailing) && previewMode.exchange(mode)!=mode)
            Logging::Log(std::format("[FX_MODE] mode={} bolt={} flash={}",mode,
                TrackShotEffect(mode,false),TrackShotEffect(mode,true)));
    }
    if(!visualSpawnHook.enabled())return;
    const auto moved=movedParams.exchange(0);
    if(moved)Logging::Log(std::format("[FX_OFFSET] parameter_lists={}",moved));
    HandlerRecord snapshot[16]{};
    {
        std::lock_guard guard(dispatchLock);
        for(unsigned i=0;i<16;++i){snapshot[i]=handlers[i];handlers[i]={};}
    }
    for(auto h:snapshot)if(h.count)Logging::Log(std::format("[FX_HANDLER] pose={:x} params={:x} count={}",h.pose,h.params,h.count));
    ParticleStats updates[2][2]{};
    EffectResult batchResults[2][2]{};
    {
        std::lock_guard guard(dispatchLock);
        for(int i=0;i<2;++i)for(int j=0;j<2;++j){
            updates[i][j]=particleStats[i][j];particleStats[i][j]={};
            batchResults[i][j]=results[i][j];results[i][j]={};
        }
    }
    for(int i=0;i<2;++i)for(int j=0;j<2;++j){
        const auto& u=updates[i][j];
        if(u.linked||u.pose||u.parameters)Logging::Log(std::format(
            "[FX_PARTICLE] {} offset={} linked={} poses={} combined={} parameters={} native={} shifted={} other={} missing={}",
            i?"flash":"bolt",j,u.linked,u.pose,u.combined,u.parameters,u.nearNative,u.nearShift,u.other,u.missing));
        const auto& c=batchResults[i][j];
        if(c.created||c.empty||c.emitters)Logging::Log(std::format(
            "[FX_RESULT] {} offset={} created={} empty={} attached={} emitters={} native={} shifted={} other={} components={} pose_handlers={} param_handlers={}",
            i?"flash":"bolt",j,c.created,c.empty,c.attached,c.emitters,c.native,c.shifted,c.other,c.components,c.poseUpdates,c.paramUpdates));
    }
    DispatchCounts counts[2]{};
    {
        std::lock_guard guard(dispatchLock);
        for(int i=0;i<2;++i){counts[i]=dispatchCounts[i];dispatchCounts[i]={};}
    }
    for(int i=0;i<2;++i){
        const auto& c=counts[i];
        if(c.seen)Logging::Log(std::format("[FX_QUEUE] {} matched={} baseline={} shifted={} original={} other={} secondary_shifted={} separate={}",
            i?"bolt":"flash",c.seen,c.baseline,c.shifted,c.original,c.other,c.secondary,c.separate));
    }
    VisualBatch* ready{};
    {
        std::lock_guard guard(visualLock);
        ready=&visualBuffers[writing];
        writing^=1;
        visualBuffers[writing].count=0;
    }
    const auto count=ready->count;
    Matrix4 model{},muzzle{};
    uintptr_t owner{},weapon{};
    const bool valid=LocalWeaponPoses(model,muzzle,owner,weapon) && ValidRigid(muzzle);
    unsigned nearby=0;
    for(unsigned j=0;j<count;++j) {
        const auto& e=ready->events[j];
        if(e.measuredFlash)
            Logging::Log(std::format("[FLASH_LOCAL] {} xyz_mm={:.1f},{:.1f},{:.1f} axis={:.3f} accepted={}",
                static_cast<const char*>(e.asset),e.flashLocal.x*1000,e.flashLocal.y*1000,e.flashLocal.z*1000,e.flashLocal.w,e.eligible));
        if(e.projectile)Logging::Log(std::format("[FX_RAY] parts={} speed={:.2f} start_error={:.3f} native_dot={:.3f} tracked_dot={:.3f}",
            e.parts,e.speed,e.startError,e.nativeDot,e.trackedDot));
        const auto& o=e.pose.o;
        const float x=o.x-muzzle.o.x,y=o.y-muzzle.o.y,z=o.z-muzzle.o.z;
        const float distance=std::sqrt(x*x+y*y+z*z);
        if(!e.cooling && (!valid || !(distance<3.f)))continue;
        if(valid && distance<3.f)++nearby;
        // Compare identities only. Never dereference saved register values or log addresses.
        unsigned ownerMask{},weaponMask{};
        for(unsigned i=0;valid && i<8;++i){
            if(e.registers[i]==owner)ownerMask|=1u<<i;
            if(e.registers[i]==weapon)weaponMask|=1u<<i;
        }
        const auto offset=valid?ComposeRigid(InverseRigid(muzzle),e.pose):Matrix4{};
        Logging::Log(std::format("[FX_SPAWN] {} source={:x} distance={:.3f} age_ms={} eligible={} requested={} valid={} rigid={} owner={:x} weapon={:x} local={:.3f},{:.3f},{:.3f} forward={:.3f},{:.3f},{:.3f}",
            static_cast<const char*>(e.asset),e.caller,distance,GetTickCount64()-e.time,e.eligible,e.shifted,valid,ValidRigid(e.pose),
            ownerMask,weaponMask,offset.o.x,offset.o.y,offset.o.z,offset.z.x,offset.z.y,offset.z.z));
    }
    const auto calls=visualCalls.exchange(0);
    if(calls && (Runtime::desktopAuditOnly||count))Logging::Log(std::format("[FX] created={} named={} nearby={} dropped={}",calls,count,nearby,visualDropped.exchange(0)));
}
#endif

bool BF2Service::HudAim(Vec2& output) {
    std::lock_guard lock(Runtime::mutex);
    return HasCurrentHudProjection() &&
        CharacterAimNdc(hudNative, hudEye, CurrentHudImageProjection(), output);
}
bool BF2Service::HudReprojection(float* rows) {
    std::lock_guard lock(Runtime::mutex);
    return HasCurrentHudProjection() &&
        CharacterHudReprojection(hudNative, hudEye, hudSourceProjection, CurrentHudImageProjection(), rows);
}
void BF2Service::ResetCameraAnchor(bool recenterOnly) {
    hudCameraValid=hudProjectionValid=false;
    if(recenterOnly) { startupLift.Cancel();cameraAnchor.Recenter(); }
    else { cameraAnchor.Reset();anchorOwner=nullptr; }
}

void BF2Service::RefreshMainView() {
    auto* renderer = GameRenderer::GetInstance();
    cachedMainView = isValidPtr(renderer) && isValidPtr(renderer->renderView) ? renderer->renderView : nullptr;
}

Matrix4* BF2Service::ProjectionOverride(RenderView* view, Matrix4* output, void* camera) {
    // Generate native depth first, outside the shared lock. The engine applies
    // its own depth conversion later; a complete reverse-Z XR matrix here
    // would be converted twice.
    ViewTrace::Observe(view,camera,view==cachedMainView.load(),_ReturnAddress());
    Matrix4* result = projectionHook.call<Matrix4*>(view, output, camera);
    if(pairPending)return result; // Trial transforms already applied at the early view hook.
    if (!Runtime::enabled || !Runtime::cameraEnabled || !Runtime::projectionEnabled || view != cachedMainView.load()) return result;
    std::lock_guard lock(Runtime::mutex);
    auto* renderer = GameRenderer::GetInstance();
    if (Runtime::enabled && Runtime::cameraEnabled && Runtime::projectionEnabled &&
        OpenXRService::xrRunning && OpenXRService::poseValid && isValidPtr(renderer) &&
        view == renderer->renderView && isValidPtr(view) && output && result == output) {
        PrepareCamera(view);
        XrFovf nativeFov{};
        hudSourceProjection=*output;
#ifdef BF2VR_DIAGNOSTICS
        Matrix4 trial{};
        const bool testing=OpenXRService::sourcePair && sourceTrial(*output,projMatrix,trial);
        const auto& submitted=testing ? trial : hudSourceProjection;
        const bool validFov=fovFromProjection(submitted,nativeFov);
        if(validFov)OpenXRService::RecordNativeFov(nativeFov);
        const bool submitNative=validFov && Runtime::nativeSubmissionFov;
        *output=testing ? trial : eyeProjection(hudSourceProjection,projMatrix,aaInactive,submitNative);
        static bool lastNative=false;
        const bool keepNative=aaInactive && submitNative && !testing;
        if(keepNative!=lastNative) {
            lastNative=keepNative;
            Logging::Log(keepNative ? "[AA] Native projection retained for AA off" : "[AA] Standard projection restored");
        }
        static bool previous=false;
        if(previous!=testing) {
            previous=testing;
            Logging::Log(std::format("[SOURCE] active={} native horizontal scale={:.4f} returned={:.4f}",testing,hudSourceProjection.x.x,output->x.x));
        }
        hudTrial=testing;
#else
        const bool validFov=fovFromProjection(*output,nativeFov);
        if(validFov)OpenXRService::RecordNativeFov(nativeFov);
        *output=eyeProjection(hudSourceProjection,projMatrix,aaInactive,validFov && Runtime::nativeSubmissionFov);
#endif
        hudProjection=*output;hudProjectionValid=true;
        projectionRevision = OpenXRService::poseRevision;
        projectionEye = OpenXRService::RenderEye();
        static bool logged = false;
        if (!logged) {
            Logging::Log("[BF2] XR FOV applied; native generator depth/W and view dimensions preserved");
            logged = true;
        }
    }
    return result;
}

namespace {
// Snapshot the completed view list before the renderer advances its frame counter.
// The saved image is older than this build, so require both the call and its continuation.
safetyhook::MidHook viewListProbe,viewInputProbe;
struct ViewInputSample {
    unsigned count{},frame{};
    uintptr_t source{},previous{};
    unsigned char data[0x1050]{};
};
thread_local ViewInputSample inputSample;
thread_local ViewPairTrial pairScratch;
std::atomic_uint listCalls{};
constexpr unsigned pairStart=180, pairLength=24, pairLast=pairStart+pairLength-1;
thread_local unsigned confirmedPairs=0, lastPairFrame=0;
thread_local Matrix4 trialPoses[2]{};
thread_local unsigned appliedMask=0;
thread_local int firstEye=0;
thread_local bool halfBaseline=false, trimWeapon=false;
void InspectViewInput(safetyhook::Context& ctx) {
    if(ctx.rcx!=reinterpret_cast<uintptr_t>(GameRenderer::GetInstance()) ||
       *reinterpret_cast<const uintptr_t*>(ctx.rsp)!=GameAddress(0x1414fe8b8))return;
    static std::atomic_uint calls{};
    if(!Runtime::enabled)return;
    if(auto mode=PairCapture::restart.exchange(0)) {
        calls=pairStart-1;
        listCalls=pairStart-1;
        confirmedPairs=lastPairFrame=0;
        PairCapture::samePose=mode==1;
        halfBaseline=mode==3;trimWeapon=mode==4 || mode==5;
        ViewTrace::pairTrial=true;
    }
    if(calls.load()>=pairLast && !PairCapture::preview)return;
    auto& snapshot=inputSample;
    snapshot.count=0;
    const auto n=++calls;
    if(n!=1 && n!=60 && n!=120 && n<pairStart)return;
    if(ctx.rcx!=reinterpret_cast<uintptr_t>(GameRenderer::GetInstance()) ||
       !IsReadable(reinterpret_cast<void*>(ctx.rcx),0x790) ||
       unsigned(ctx.rdx)!=1 || !IsReadable(reinterpret_cast<void*>(ctx.r8),sizeof(snapshot.data))) {
        Logging::Log(std::format("[ViewInput] skipped sample={} count={}",n,unsigned(ctx.rdx)));
        return;
    }
    snapshot.source=ctx.r8;
    memcpy(&snapshot.previous,reinterpret_cast<void*>(ctx.rcx+0x538),8);
    memcpy(&snapshot.frame,reinterpret_cast<void*>(ctx.rcx+0x788),4);
    memcpy(snapshot.data,reinterpret_cast<void*>(ctx.r8),sizeof(snapshot.data));
    snapshot.count=1;
    // Continue only after a verified pair on the immediately preceding engine frame.
    if(n==pairStart ? ViewTrace::pairTrial.exchange(false) :
       (n>pairStart && confirmedPairs==n-pairStart && snapshot.frame==lastPairFrame+1)) {
        unsigned priorCount{};
        memcpy(&priorCount,reinterpret_cast<void*>(ctx.rcx+0x530),4);
        if(priorCount!=(n==pairStart?1u:2u) || !snapshot.previous || snapshot.previous==ctx.r8 ||
           !pairScratch.prepare(reinterpret_cast<void*>(ctx.r8))) {
            Logging::Log("[ViewPair] Input did not match the single-view baseline, skipped");
            return;
        }
        std::array<XrView,2> eyes{};
        {
            std::lock_guard lock(Runtime::mutex);
            if(!OpenXRService::SnapshotEyes(eyes)) {
                Logging::Log("[ViewPair] No active pose, skipped");
                return;
            }
            if(PairCapture::pairedRun) {
                PairCapture::activePose=OpenXRService::poseRevision;
                if(startupLift.Sample(OpenXRService::xrFrameState.predictedDisplayTime*1e-9,
                    BF2Service::headCenterMatrix.o.y,OpenXRService::poseTracked && OpenXRService::xrFocused))
                    cameraAnchor.Recenter();
                // Paired views bypass PrepareCamera. Apply the settings once for both eyes.
                UpdateVisuals(Runtime::cameraEnabled && !Runtime::desktopAuditOnly);
            }
            auto anchor=cameraAnchor;
            auto native=pairScratch.views[0].read<Matrix4>(0);
            if(abilityProbe && PairCapture::preview && ValidRigid(native)) {
                static Matrix4 prior{},origin{};
                static uint64_t last=0;
                static unsigned sample=0;
                const auto event=abilityStart.load();
                const auto age=GetTickCount64()-event;
                if(event!=last){last=event;origin=prior;sample=0;}
                constexpr unsigned times[]={0,150,400,800,1500,2500,4000,6000,9000};
                if(event && age<10000 && sample<std::size(times) && age>=times[sample] && ValidRigid(origin)){
                    ++sample;
                    auto diff=ComposeRigid(InverseRigid(origin),native);
                    Matrix4 model{},socket{};
                    uintptr_t soldier{},weapon{};
                    if(LocalWeaponPoses(model,socket,soldier,weapon) && ValidRigid(model) && ValidRigid(socket)){
                        const auto rel=InverseRigid(native);
                        auto m=ComposeRigid(rel,model),s=ComposeRigid(rel,socket);
                        Logging::Log(std::format("[AbilityPose] +{}ms profile={} model={:.3f},{:.3f},{:.3f} tip={:.3f},{:.3f},{:.3f}",
                            age,boreProfile.load(),m.o.x,m.o.y,m.o.z,s.o.x,s.o.y,s.o.z));
                    }
                    Logging::Log(std::format("[AbilityCam] slot={} +{}ms relative=({:.3f},{:.3f},{:.3f}) facing={:.3f}",
                        abilitySlot.load(),age,diff.o.x,diff.o.y,diff.o.z,diff.z.z));
                }
                prior=native;
            }
            firstEye=0; // Keep each renderer history attached to one physical eye.
            const float units=Runtime::worldUnitsPerMeter.load();
            if(!anchor.Apply(native,fromOpenXR(eyes[firstEye]),BF2Service::headCenterMatrix,trialPoses[0],units) ||
               !anchor.PreviewEye(fromOpenXR(eyes[1-firstEye]),BF2Service::headCenterMatrix,trialPoses[1],units)) {
                Logging::Log("[ViewPair] Invalid camera, skipped");
                return;
            }
            if(PairCapture::preview)cameraAnchor=anchor;
        }
        // Hold slot zero fixed so we can match the same weapon landmarks across trials.
        if(PairCapture::samePose)trialPoses[1]=trialPoses[0];
        else if(halfBaseline) {
            const auto& a=trialPoses[0].o;
            auto& b=trialPoses[1].o;
            b.x=(a.x+b.x)*.5f;
            b.y=(a.y+b.y)*.5f;
            b.z=(a.z+b.z)*.5f;
        }
        PairCapture::quarantine.store(3);
        appliedMask=0;
        if(n==pairLast || PairCapture::pairedRun) {
            if(trimWeapon) {
                const auto& a=trialPoses[0].o;
                const auto& b=trialPoses[1].o;
                float x=a.x-b.x,y=a.y-b.y,z=a.z-b.z;
                PairCapture::weaponTrim=.25f*std::sqrt(x*x+y*y+z*z);
            }
            PairCapture::trigger=snapshot.frame;
        }
        if(!PairCapture::preview)Logging::Log(std::format("[ViewPair] Paired camera trial, first eye={}",firstEye));
        // Change only the builder's volatile arguments, leaving the caller intact.
        pairPending=true;
        ctx.r8=reinterpret_cast<uintptr_t>(pairScratch.views.data());
        ctx.rdx=2;
    }
}
void CompareViewInput(uintptr_t list,unsigned frame) {
    auto& snapshot=inputSample;
    if(!snapshot.count || snapshot.frame!=frame)return;
    snapshot.count=0;
    const auto* data=snapshot.data;
    const auto* built=reinterpret_cast<const unsigned char*>(list);
    auto equal=[&](size_t offset,size_t size){return !memcmp(data+offset,built+offset,size);};
    uintptr_t begin{},end{},custom{},output{};
    unsigned short rect[4]{};
    int index{};
    memcpy(&begin,data+0x9e0,8);memcpy(&end,data+0x9e8,8);
    memcpy(&custom,data+0xf00,8);memcpy(&output,data+0xf10,8);
    memcpy(rect,data+0xf18,8);memcpy(&index,data+0xf20,4);
    Logging::Log(std::format("[ViewInput] frame={} separate={} reused={} aligned={} emptyList={} custom={} output={} index={} rect={},{},{}x{}",
        frame,snapshot.source!=list,snapshot.previous==list,snapshot.source%16==0,begin==end,custom!=0,output!=0,index,
        rect[0],rect[1],rect[2],rect[3]));
    Logging::Log(std::format("[ViewInput] unchanged matrices first={} prior={} third={} projection={} outputRef={} inputUnmodified={}",
        equal(0,64),equal(0x4f0,64),equal(0xa00,64),equal(0x330,64),equal(0xf10,8),
        IsReadable(reinterpret_cast<void*>(snapshot.source),sizeof(snapshot.data)) &&
        !memcmp(data,reinterpret_cast<void*>(snapshot.source),sizeof(snapshot.data))));
}
void InspectViewList(safetyhook::Context& ctx) {
    const bool paired=pairPending;
    if(paired) {
        pairPending=false;
    }
    auto& calls=listCalls;
    if(!paired && (!Runtime::enabled || (calls.load()>=pairLast+2 && calls.load()!=pairStart+confirmedPairs-1)))return;
    const unsigned n=++calls;
    if(!paired && n!=1 && n!=60 && n!=120 && n<pairStart)return;
    if(paired || n>=pairStart) {
        std::lock_guard lock(Runtime::mutex);
        auto* previous=BF2Service::cachedMainView.load();
        BF2Service::RefreshMainView();
        if(previous && anchorOwner==previous)anchorOwner=BF2Service::cachedMainView.load();
    }
    const auto base=ctx.rbx;
    if(!base || base!=reinterpret_cast<uintptr_t>(GameRenderer::GetInstance()) ||
       !IsReadable(reinterpret_cast<void*>(base),0x2630))return;
    auto read=[]<typename T>(uintptr_t addr,T& value){memcpy(&value,reinterpret_cast<void*>(addr),sizeof(T));};
    unsigned count{},frame{};
    uintptr_t list{},outputs{},end{},capacity{};
    read(base+0x530,count);read(base+0x538,list);read(base+0x788,frame);
    read(base+0x2618,outputs);read(base+0x2620,end);read(base+0x2628,capacity);
    auto slots=[&](uintptr_t limit)->int {
        if(!outputs || limit<outputs || limit-outputs>64*0x228 || (limit-outputs)%0x228)return -1;
        return int((limit-outputs)/0x228);
    };
    if(!PairCapture::preview)Logging::Log(std::format("[ViewList] sample={} frame={} count={} possibleOutputs={} possibleCapacity={}",
        n,frame,count,slots(end),slots(capacity)));
    if(!count || count>8 || !IsReadable(reinterpret_cast<void*>(list),count*0x1050))return;
    if(paired) {
        bool posesMatch=false;
        if(count==2) {
            Matrix4 left{},right{};
            read(list,left);read(list+0x1050,right);
            posesMatch=appliedMask==3 && SameRigid(left,trialPoses[0]) && SameRigid(right,trialPoses[1]);
            float dx=left.o.x-right.o.x,dy=left.o.y-right.o.y,dz=left.o.z-right.o.z;
            if(!PairCapture::preview)Logging::Log(std::format("[ViewPair] earlyMask={} matchFirst={} matchSecond={} separation={:.5f}",
                appliedMask,SameRigid(left,trialPoses[0]),SameRigid(right,trialPoses[1]),std::sqrt(dx*dx+dy*dy+dz*dz)));
        }
        uintptr_t a{},b{};
        if(count==2) {
            read(list+0xf10,a);
            read(list+0x1050+0xf10,b);
        }
        if(posesMatch && frame==inputSample.frame && ViewPairTrial::distinct(outputs,end,capacity,a,b)) {
            ++confirmedPairs;
            lastPairFrame=frame;
            if(PairCapture::pairedRun) {
                for(unsigned slot=0;slot<2;++slot) {
                    Matrix4 proj{}; XrFovf f{};
                    read(list+slot*0x1050+0x330,proj);
                    if(!fovFromProjection(proj,f) || f.angleLeft>-.35f || f.angleRight<.35f ||
                       f.angleUp<.35f || f.angleDown>-.35f) {
                        Logging::Log("[PairXR] Invalid source projection");
                        return;
                    }
                    PairCapture::framing[slot]={f.angleLeft,f.angleRight,f.angleUp,f.angleDown};
                }
                if(PairCapture::preview) {
                    std::lock_guard lock(Runtime::mutex);
                    if(PairCapture::activePose.load()==OpenXRService::poseRevision) {
                        hudCameraValid=cameraAnchor.Native(hudNative);
                        hudEye=trialPoses[0];
                        read(list+0x330,hudSourceProjection);
                        hudProjection=hudSourceProjection;
                        hudTrial=false;
                        hudProjectionValid=true;
                        BF2Service::projectionRevision=OpenXRService::poseRevision;
                        BF2Service::projectionEye=OpenXRService::RenderEye();
                    }
                }
                PairCapture::verifiedPose=PairCapture::activePose.load();
                PairCapture::verified=frame;
            }
        }
        if(!PairCapture::preview)Logging::Log(std::format("[ViewPair] confirmed={}/{}",confirmedPairs,pairLength));
        if(!PairCapture::preview)Logging::Log(std::format("[ViewPair] frame={} sameFrame={} distinctOutputs={} count={}",
            frame,frame==inputSample.frame,ViewPairTrial::distinct(outputs,end,capacity,a,b),count));
    }
    if(count==1)CompareViewInput(list,frame);
    for(unsigned i=0;i<count;++i) {
        auto record=list+0x1050*i;
        uintptr_t output{},custom{};
        unsigned short rect[4]{};
        int index{};
        read(record+0xf00,custom);read(record+0xf10,output);
        read(record+0xf18,rect);read(record+0xf20,index);
        if(!PairCapture::preview)Logging::Log(std::format("[ViewList] slot={} rect={},{},{}x{} indexedOutput={} custom={} index={}",
            i,rect[0],rect[1],rect[2],rect[3],outputs!=0 && output==outputs+i*0x228,custom!=0,index));
    }
}
void InstallViewListProbe() {
    const unsigned char expected[]={0xe8,0xf8,0x96,0,0,0xff,0x83,0x88,7,0,0,0x48,0x8d,0x8b,0x78,6,0,0};
    auto* call=reinterpret_cast<unsigned char*>(GameAddress(0x1414fe8b3));
    if(!IsReadable(call,sizeof(expected)) || memcmp(call,expected,sizeof(expected))) {
        Logging::Log("[ViewList] Unexpected view builder layout, skipped");
        return;
    }
    auto result=safetyhook::MidHook::create(call+5,InspectViewList);
    if(result)viewListProbe=std::move(*result);
    Logging::Log(result?"[ViewList] Observation enabled":"[ViewList] Observation unavailable");
    const unsigned char setup[]={0x8b,0x94,0x24,0xa0,0,0,0,0x4c,0x8b,0xc6,0x48,0x8b,0xcb};
    if(!result || !IsReadable(call-sizeof(setup),sizeof(setup)) || memcmp(call-sizeof(setup),setup,sizeof(setup))) {
        Logging::Log("[ViewInput] Unexpected setup, skipped");
        return;
    }
    const unsigned char entry[]={0x48,0x8b,0xc4,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57};
    auto* builder=reinterpret_cast<unsigned char*>(GameAddress(0x141507fb0));
    if(!IsReadable(builder,sizeof(entry)) || memcmp(builder,entry,sizeof(entry))) {
        Logging::Log("[ViewInput] Builder entry mismatch, skipped");
        return;
    }
    auto before=safetyhook::MidHook::create(builder,InspectViewInput);
    if(before)viewInputProbe=std::move(*before);
    Logging::Log(before?"[ViewInput] Observation enabled":"[ViewInput] Observation unavailable");
}
}
int BF2Service::Initialize() {
    if (!ValidateGameAddresses()) return -1;
    if(ViewTrace::enabled || PairCapture::automatic)InstallViewListProbe();
    RefreshMainView();
    // The inspected routine takes (RenderView*, Matrix4* output, camera*) and
    // returns output. Reject a mismatched prologue instead of trusting the RVA.
    auto result = safetyhook::InlineHook::create(reinterpret_cast<void*>(OFFSETMAKEPROJECTION),
        reinterpret_cast<void*>(ProjectionOverride), safetyhook::InlineHook::StartDisabled);
    if (!result) { Logging::Log("[BF2] Projection-generator hook creation failed", static_cast<int>(result.error().type)); return -1; }
    projectionHook = std::move(*result);
    if (auto enabled = projectionHook.enable(); !enabled) {
        Logging::Log("[BF2] Projection-generator hook enable failed", static_cast<int>(enabled.error().type)); return -1;
    }
    Logging::Log("[BF2] Projection-generator hook installed; late source-copy/epilogue overrides removed");
    auto* earlyAddress = reinterpret_cast<void*>(OFFSETEARLYVIEW);
    auto early = safetyhook::MidHook::create(earlyAddress, [](safetyhook::Context& ctx) {
        if(pairPending && Runtime::enabled) {
            auto* renderer=GameRenderer::GetInstance();
            if(!isValidPtr(renderer))return;
            const auto start=reinterpret_cast<uintptr_t>(renderer->renderView);
            if(ctx.rcx!=start && ctx.rcx!=start+0x1050)return;
            auto* candidate=reinterpret_cast<RenderView*>(ctx.rcx);
            if(!isValidPtr(candidate))return;
            const unsigned slot=ctx.rcx==start?0:1;
            candidate->transform=trialPoses[slot];
            *reinterpret_cast<uint32_t*>(ctx.rcx+0xf0)|=9u;
            ctx.r8|=9u;
            appliedMask|=1u<<slot;
            return;
        }
        // Compare addresses only before the lock: never dereference the cached view.
        if (!Runtime::enabled || !Runtime::cameraEnabled || reinterpret_cast<RenderView*>(ctx.rcx) != cachedMainView.load()) return;
        std::lock_guard lock(Runtime::mutex);
        if (!Runtime::enabled || !Runtime::cameraEnabled || !OpenXRService::xrRunning || !OpenXRService::poseValid) return;
        auto* view = reinterpret_cast<RenderView*>(ctx.rcx);
        auto* renderer = GameRenderer::GetInstance();
        if (!isValidPtr(renderer) || view != renderer->renderView || !isValidPtr(view)) return;
        PrepareCamera(view);
        // Inspected engine bits: 0x1 rebuilds view/projection derivatives;
        // 0x8 rebuilds its culling view. Both dirty and requested masks must agree.
        const uint32_t mask = Runtime::cullingEnabled ? 0x9u : 0x1u;
        *reinterpret_cast<uint32_t*>(reinterpret_cast<unsigned char*>(view) + 0xf0) |= mask;
        ctx.r8 |= mask;
        static bool logged = false;
        if (!logged) { Logging::Log("[BF2] Main cached view marked for XR matrix rebuild before engine flag checks"); logged = true; }
    });
    if (!early) { Logging::Log("[BF2] Early view hook failed", static_cast<int>(early.error().type)); return -1; }
    earlyViewHook = std::move(*early);


    // Completed-frame capture scales the native game backbuffer into XR.
    // Changing only engine viewport dimensions to the XR texture dimensions
    // clips a 2704-high view inside a 1440-high desktop backbuffer.
    Logging::Log("[BF2] Native game viewport retained; XR dimensions used only for destination textures");

    Logging::Log("[BF2] VR TAA rejection enabled. Quest uses keyboard and mouse bindings.");
    return 0;
}

void BF2Service::RestoreVisualSettings() {
    NativeEye::request=-1.f;
    if(auto* game=GameRenderer::GetInstance(); NativeEye::trial.owner && isValidPtr(game)) {
        auto* current=game->gameRenderSettings;
        if(isValidPtr(current)) NativeEye::trial.Step(current,current->resolutionScale,-1.f);
    }
    // Keep pass-through hooks alive: callbacks may have entered before disable.
    for (const auto& [settings, original] : fovSnapshots) if (isValidPtr(GameRenderer::GetInstance()) && GameRenderer::GetInstance()->gameRenderSettings == settings && isValidPtr(settings) && settings->forceFov==appliedFov) settings->forceFov = original;
    UpdateVisuals(false);
    fovSnapshots.clear();
    auto* renderer = GameRenderer::GetInstance();
    if (isValidPtr(renderer) && isValidPtr(renderer->renderView))
        *reinterpret_cast<uint32_t*>(reinterpret_cast<unsigned char*>(renderer->renderView) + 0xf0) |= 0x9u;
}
int BF2Service::Uninitialize() {
    RestoreVisualSettings();
    return 0;
}
}  // namespace BF2VR
