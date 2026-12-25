// Copyright Ethan Porcaro

// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.

#include <Engine/BF2Service.h>
#include <OpenXRService.h>
#include <Classes.h>
#include <Logging.h>
#include <ActionsService.h>
#include <D3DService.h>
#include <Runtime.h>
#include <Timing.h>
#include <CameraAnchor.h>
#include <VisualOverrides.h>
#include <AimProjection.h>
#include <unordered_map>
#include <intrin.h>
#include <format>
#include <fstream>
#include <iomanip>
#include <vector>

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
    const bool applied=taa.Update(world,enable,desired);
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
    Matrix4* result = projectionHook.call<Matrix4*>(view, output, camera);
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

int BF2Service::Initialize() {
    if (!ValidateGameAddresses()) return -1;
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
