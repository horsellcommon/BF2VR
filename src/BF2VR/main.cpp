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
#include <PairCapture.h>
#include <LightingCapture.h>
#include <Windows.h>
#include <SceneComposite.h>
#include <RendererHost.h>
#include <cstdio>
#include <Logging.h>
#include <BF2Service.h>
#include <D3DService.h>
#include <OpenXRService.h>
#include <ActionsService.h>
#include <Runtime.h>
#ifdef BF2VR_DIAGNOSTICS
#include <CrashTrace.h>
#endif
#include <filesystem>
#include <fstream>
#include <format>
#include <WorldScale.h>
#include <SquareSource.h>
#include <MenuInput.h>
#include <VrOptions.h>
#ifdef BF2VR_DIAGNOSTICS
#include <MarkerCameraAudit.h>
#include <MarkerGeometryAudit.h>
#endif
#include <WeaponRay.h>
#include <WeaponProbe.h>
namespace BF2VR {
LPTOP_LEVEL_EXCEPTION_FILTER previousFilter = nullptr;
void ReadHorizontalScale(const std::filesystem::path& folder) {
    std::ifstream file(folder/L"HorizontalScale.txt");
    float value;char extra;
    if(!(file>>value) || file>>extra || !std::isfinite(value) || value<1.f || value>1.30f)
        value=Runtime::defaultHorizontalScale;
    Runtime::horizontalScale=value;
}
void Shutdown() {
    Logging::Log("[CORE] Stopping VR callbacks");
    Runtime::enabled=false;
    {
        // Drain in-flight frame/camera work before releasing shared resources.
        // Window messages, input release and XR shutdown can all wait for
        // other threads, so none of those operations may hold this mutex.
        std::lock_guard lock(Runtime::mutex);
        if(!Runtime::desktopAuditOnly)BF2Service::Uninitialize();
    }
    Logging::Log("[CORE] Camera restored; releasing HUD and input");
    D3DService::Uninitialize();
    if(!Runtime::desktopAuditOnly) {
        Logging::Log("[CORE] Closing OpenXR");
        OpenXRService::Uninitialize();
    }
    if(squareSource.state!=SquareSource::Idle) {
        Logging::Log("[CORE] Requesting desktop size after VR shutdown");
        squareSource.WatchExit();
        const auto start=GetTickCount64();
        if(squareSource.Restore(start)) {
            while(squareSource.exitFrames<4 && GetTickCount64()-start<5000 &&
                  IsWindow(squareSource.window))Sleep(20);
            Logging::Log(squareSource.exitFrames>=4 ?
                "[CORE] Four successful desktop frames at original resolution" :
                "[CORE] Desktop frames unconfirmed after resize");
        } else Logging::Log("[CORE] Desktop resize request failed");
        squareSource.exitSize=0;
    }
    SetUnhandledExceptionFilter(previousFilter);
#ifdef BF2VR_DIAGNOSTICS
    CrashTrace::Stop();
#endif
    Logging::Log("[CORE] Mod disabled. Restart the game before loading again. DLL retained for callback safety.");
#ifdef BF2VR_DIAGNOSTICS
    FreeConsole();
#endif
}
void ApplyHudScaleFile(const std::filesystem::path& folder) {
    std::ifstream file(folder/L"HudScale.txt");
    float scale=0.f;char extra=0;
    if(!(file>>scale) || (file>>extra) || !std::isfinite(scale) || scale<.25f || scale>1.f)return;
    static float previous=0.f;
    if(scale==previous)return;
    const std::string shader=std::format(R"(Texture2D image:register(t0);SamplerState linearClamp:register(s0);
struct V{{float4 position:SV_Position;float2 uv:TEXCOORD0;}};
float4 PS(V v):SV_Target{{float2 p=(v.uv-.5)/{:.6f}+.5;if(any(p<0)||any(p>1))return 0;return image.Sample(linearClamp,p);}})",scale);
    std::lock_guard lock(Runtime::mutex);
    D3DService::QueueHudShader(shader);
    Runtime::hudScale=scale;
    previous=scale;
}
DWORD WINAPI MainThread(void*) {
    HMODULE pinned = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
        reinterpret_cast<LPCWSTR>(&MainThread), &pinned);
#ifdef BF2VR_DIAGNOSTICS
    AllocConsole();
    FILE* stream = nullptr; freopen_s(&stream, "CONOUT$", "w", stdout);
#endif
    Logging::Log("[CORE] BF2VR improved; offline Arcade only");
    previousFilter = SetUnhandledExceptionFilter(Logging::UnhandledHandler);
#ifdef BF2VR_DIAGNOSTICS
    CrashTrace::Start();
#endif
    Logging::Log("[CORE] BF2VR 0.6.0");
    Runtime::nativeSubmissionFov=true;
    Runtime::visualEnabled=false;
    wchar_t modulePath[32768]{};
    GetModuleFileNameW(pinned, modulePath, 32768);
    const auto folder = std::filesystem::path(modulePath).parent_path();
    ReadHorizontalScale(folder);
    PairCapture::samePose=GetFileAttributesW((folder/L"SamePose.flag").c_str())!=INVALID_FILE_ATTRIBUTES;
    ViewTrace::pairTrial=GetFileAttributesW((folder/L"ViewPairTrial.flag").c_str())!=INVALID_FILE_ATTRIBUTES;
    if(ViewTrace::pairTrial && GetFileAttributesW((folder/L"SaveLighting.flag").c_str())!=INVALID_FILE_ATTRIBUTES) {
        try {
            LightingCapture::pixels.resize(4*LightingCapture::imagePixels);
            LightingCapture::enabled=true;
        } catch(const std::bad_alloc&) { Logging::Log("[Lighting] CPU buffer unavailable"); }
    }
    const bool manualPair=ViewTrace::pairTrial && LightingCapture::enabled;
    if(manualPair)ViewTrace::pairTrial=false;
    abilityProbe=GetFileAttributesW((folder/L"AbilityProbe.flag").c_str())!=INVALID_FILE_ATTRIBUTES;
    throwProbe=GetFileAttributesW((folder/L"ThrowProbe.flag").c_str())!=INVALID_FILE_ATTRIBUTES;
    PairCapture::automatic=GetFileAttributesW((folder/L"NativeStereo.flag").c_str())!=INVALID_FILE_ATTRIBUTES;
    if(PairCapture::automatic)LightingCapture::enabled=true;
    ViewTrace::enabled=GetFileAttributesW((folder/L"ViewTrace.flag").c_str())!=INVALID_FILE_ATTRIBUTES;
    NativeEye::highRes=GetFileAttributesW((folder/L"SceneComposite.flag").c_str())!=INVALID_FILE_ATTRIBUTES;
    NativeEye::enabled=GetFileAttributesW((folder/L"NativeEyeProbe.flag").c_str())!=INVALID_FILE_ATTRIBUTES;
    VrOptions::Initialize(folder);
#ifdef BF2VR_DIAGNOSTICS
    Runtime::desktopAuditOnly=GetFileAttributesW((folder/L"DesktopHudAudit.flag").c_str())!=INVALID_FILE_ATTRIBUTES;
#endif
    Runtime::hudAnchorsEnabled=GetFileAttributesW((folder/L"EnableHudAnchors.flag").c_str())!=INVALID_FILE_ATTRIBUTES;
#ifdef BF2VR_DIAGNOSTICS
    Runtime::questInputTrace=GetFileAttributesW((folder/L"QuestInputTrace.flag").c_str())!=INVALID_FILE_ATTRIBUTES;
#endif
    bool failed=false;
    if(!ValidateGameAddresses()) {
        Logging::Log("[CORE] Unsupported game image or camera signature. No hooks installed.");
        // Full shutdown touches the renderer, which has not been validated.
        Runtime::enabled=false;
        SetUnhandledExceptionFilter(previousFilter);
#ifdef BF2VR_DIAGNOSTICS
        CrashTrace::Stop();
        FreeConsole();
#endif
        return 1;
    }
#ifdef BF2VR_DIAGNOSTICS
    // Install while callbacks are inert, before OpenXR and graphics initialization.
    if(GetFileAttributesW((folder/L"ObserveEffects.flag").c_str())!=INVALID_FILE_ATTRIBUTES)
        BF2Service::StartWeaponEffects();
#else
    BF2Service::StartWeaponEffects();
#endif
    if(Runtime::desktopAuditOnly) {
        Runtime::cameraEnabled=false;Runtime::visualEnabled=false;Runtime::poseEnabled=false;
        Logging::Log("[CORE] DESKTOP AUDIT ONLY: no OpenXR session, camera hooks or controller hooks");
        failed=D3DService::CaptureResources() || D3DService::Initialize();
    } else {
        failed=D3DService::CaptureResources() ||
            OpenXRService::Initialize() || ActionsService::Initialize() ||
            BF2Service::Initialize() || D3DService::Initialize();
    }
    if(failed) { Logging::Log("[CORE] Startup failed; rolling back allocated resources");Shutdown();return 1; }
    {
        std::lock_guard lock(Runtime::mutex);
        if((!Runtime::desktopAuditOnly || Runtime::hudAnchorsEnabled) && GetFileAttributesW((folder/L"DisableHudTransform.flag").c_str())==INVALID_FILE_ATTRIBUTES) {
            std::ifstream shaderFile(folder/L"HudTransform.hlsl");
            std::string shader{std::istreambuf_iterator<char>(shaderFile),{}};
            if(shader.empty() || shader.size()>65536)shader=R"(Texture2D image:register(t0);SamplerState linearClamp:register(s0);
struct V{float4 position:SV_Position;float2 uv:TEXCOORD0;};
float4 PS(V v):SV_Target{float2 p=(v.uv-.5)/.4+.5;if(any(p<0)||any(p>1))return 0;return image.Sample(linearClamp,p);})";
            D3DService::ConfigureStartupHud(shader);
        }
    }
#ifdef BF2VR_DIAGNOSTICS
    // Read once so StopWeapon.flag still disables tracking for the current session.
    WeaponProbe::requested=!Runtime::desktopAuditOnly &&
        GetFileAttributesW((folder/L"EnableWeaponTracking.flag").c_str())!=INVALID_FILE_ATTRIBUTES;
    if(Runtime::desktopAuditOnly && GetFileAttributesW((folder/L"ObserveMarkerCamera.flag").c_str())!=INVALID_FILE_ATTRIBUTES)MarkerCameraAudit::Initialize();
#else
    WeaponMotion::requestedMode=WeaponMotion::Absolute|WeaponMotion::FixedPivot|WeaponMotion::PreserveOrigin|
        WeaponMotion::ModelGrip|WeaponMotion::WorldProjection|WeaponMotion::ControllerOrientation;
    WeaponMotion::pivotCm=WeaponMotion::Pack(0,-1,1);
    boreMm=-5;
    boreTrim=PackBore(35433,-10,0);
    WeaponProbe::requested=true;
#endif
    const bool hot=GetFileAttributesW((folder/L"HotReload.flag").c_str())!=INVALID_FILE_ATTRIBUTES;
    auto reload=[&] {
        const auto hr=LiveRenderer().Reload(folder,D3DService::pDevice,D3DService::pContext);
        Logging::Log(SUCCEEDED(hr)?"[RELOAD] Renderer active":"[RELOAD] Rejected renderer, retaining previous path",static_cast<int>(hr));
    };
    bool held=false;
    if(hot)reload();
    Runtime::enabled=true;
    Logging::Log("[CORE] Ready. END or StopMod.flag disables the mod. Core changes require a restart.");
#ifdef BF2VR_DIAGNOSTICS
    const auto captureOnlyFlag = std::filesystem::path(modulePath).parent_path() / L"CaptureOnly.flag";
    std::string lastHudSelection;
#endif
    std::string lastScaleText;
    unsigned controlPoll = 0;
    bool requested=false;
    const bool autoSquare=GetFileAttributesW((folder/L"KeepWindowSize.flag").c_str())==INVALID_FILE_ATTRIBUTES;
#ifdef BF2VR_DIAGNOSTICS
    bool partsKeyDown=false,shiftKeyDown=false,sectionKeyDown=false;
    ULONGLONG traceStart=0;
    auto saveTrace=[&] {
        BF2Service::SavePoseTrace(folder/(L"PoseTrace-"+std::to_wstring(traceStart)+L".csv"));
        traceStart=0;
    };
#endif
    while (!(GetAsyncKeyState(VK_END) & 0x8000)) {
        LightingCapture::Save(folder);
        if(PairCapture::preview) {
            for(unsigned percent:{60u,70u,80u}) {
                if(DeleteFileW((folder/(L"Arms"+std::to_wstring(percent)+L".flag")).c_str()))
                    PairCapture::requestedArmPercent=percent;
            }
        }
        if(manualPair && !PairCapture::busy) {
            const unsigned mode=DeleteFileW((folder/L"CaptureControl.flag").c_str())?1u:
                                DeleteFileW((folder/L"CaptureFull.flag").c_str())?2u:
                                DeleteFileW((folder/L"CaptureHalf.flag").c_str())?3u:
                                DeleteFileW((folder/L"CaptureWeapon.flag").c_str())?4u:
                                DeleteFileW((folder/L"RunPair.flag").c_str())?5u:
                                DeleteFileW((folder/L"PreviewPair.flag").c_str())?6u:0u;
            if(mode) {
                PairCapture::busy=true;
                PairCapture::request=mode;
            }
        }
        if(hot) {
            const bool key=GetForegroundWindow()==D3DService::gameWindow && (GetAsyncKeyState(VK_F10)&0x8000);
            if((key && !held) || DeleteFileW((folder/L"ReloadRenderer.flag").c_str()))reload();
            held=key;
        }
#ifdef BF2VR_DIAGNOSTICS
        if(Runtime::desktopAuditOnly && GetForegroundWindow()==D3DService::gameWindow) {
            static bool wasF6=false;
            const bool f6=(GetAsyncKeyState(VK_F6)&0x8000)!=0;
            if(f6 && !wasF6) {
                OpenGlove::mode=OpenGlove::mode.load()?0:1;
                Logging::Log(std::format("[HANDS] Bind pose {}",OpenGlove::mode.load()));
            }
            wasF6=f6;
            const bool sectionKey=(GetAsyncKeyState(VK_F11)&0x8000)!=0;
            if(sectionKey && !sectionKeyDown) {
                const unsigned mode=WeaponProbe::armSelection.load()?0u:1u;
                WeaponProbe::armSelection=mode;
                Logging::Log(std::format("[HANDS] Left motion {} (0 = native)",mode));
            }
            sectionKeyDown=sectionKey;
            const bool stock=(GetAsyncKeyState(VK_F8)&0x8000)!=0;
            const bool modified=(GetAsyncKeyState(VK_F9)&0x8000)!=0;
            if(!partsKeyDown && stock!=modified)
                MarkerGeometryAudit::Request(folder/((stock?L"Stock-":L"Modified-")+std::to_wstring(GetTickCount64())),
                                             false,false,false,true);
            partsKeyDown=stock||modified;
            const bool shift=(GetAsyncKeyState(VK_F10)&0x8000)!=0;
            if(shift && !shiftKeyDown)WeaponProbe::until=GetTickCount64()+3000;
            shiftKeyDown=shift;
        }
#endif
        const bool optionsChanged=VrOptions::Update();
        if (++controlPoll >= 50 || optionsChanged) {
            controlPoll = 0;
#ifdef BF2VR_DIAGNOSTICS
            BF2Service::ReportEffects(folder);
#endif
            ReadHorizontalScale(folder);
            float lookSpeed=Runtime::defaultQuestTurnSpeed;char lookTrailing=0;
            std::ifstream lookFile(folder/L"TurnSpeed.txt");
            if(!lookFile)lookFile.open(folder/L"QuestLookSpeed.txt");
            if(!(lookFile>>lookSpeed) || (lookFile>>lookTrailing) || !std::isfinite(lookSpeed) ||
                lookSpeed<100.f || lookSpeed>2000.f)lookSpeed=Runtime::defaultQuestTurnSpeed;
            Runtime::questLookSpeed=lookSpeed;
            ApplyHudScaleFile(folder);
            const auto stopMarker=folder/L"StopMod.flag";
            if(GetFileAttributesW(stopMarker.c_str())!=INVALID_FILE_ATTRIBUTES && DeleteFileW(stopMarker.c_str()))break;
            const bool anchors=GetFileAttributesW((folder/L"EnableHudAnchors.flag").c_str())!=INVALID_FILE_ATTRIBUTES;
            if(Runtime::hudAnchorsEnabled.exchange(anchors)!=anchors)Logging::Log(anchors?"[HUD_ANCHOR] Experimental placement requested":"[HUD_ANCHOR] Native producer placement restored");
            int markerMode=1;std::ifstream markerModeFile(folder/L"MarkerProjectionMode.txt");
            if(!(markerModeFile>>markerMode)||(markerMode!=0 && markerMode!=1))markerMode=1;
            if(Runtime::hudMarkerReprojection.exchange(markerMode==1)!=(markerMode==1))Logging::Log(markerMode?"[HUD_ANCHOR] Character-camera marker reprojection":"[HUD_ANCHOR] Preserve native marker screen positions");
#ifdef BF2VR_DIAGNOSTICS
            if(Runtime::desktopAuditOnly) {
                float x=0,y=0;std::ifstream input(folder/L"AimOffsetTest.txt");
                if(!(input>>x>>y)||!std::isfinite(x)||!std::isfinite(y)||std::abs(x)>1||std::abs(y)>1)x=y=0;
                Runtime::hudTestAimX=x;Runtime::hudTestAimY=y;
            }
            const bool hideArms=GetFileAttributesW((folder/L"HideArms.flag").c_str())!=INVALID_FILE_ATTRIBUTES;
            if(WeaponProbe::hideArms.exchange(hideArms)!=hideArms)
                Logging::Log(hideArms?"[PARTS] First-person arm filter enabled":"[PARTS] Arm filter off");
            if(Runtime::desktopAuditOnly && DeleteFileW((folder/L"ShiftWeapon.flag").c_str())) {
                WeaponProbe::until=GetTickCount64()+3000;
                Logging::Log("[WEAPON] Three-second desktop shift requested");
            }
            if(!Runtime::desktopAuditOnly) {
                const auto barrelEnd=WeaponProbe::barrelUntil.load();
                if(barrelEnd && GetTickCount64()>=barrelEnd) {
                    WeaponProbe::barrelMask=0;
                    WeaponProbe::barrelUntil=0;
                    std::ofstream(folder/L"BarrelCheck.log",std::ios::app)
                        <<"seen "<<WeaponProbe::barrelSeen.load()<<" transformed "<<WeaponProbe::barrelApplied.load()<<'\n';
                } else if(!barrelEnd && DeleteFileW((folder/L"CheckBarrel.flag").c_str())) {
                    WeaponProbe::barrelSeen=0;
                    WeaponProbe::barrelApplied=0;
                    WeaponProbe::barrelMask=16;
                    WeaponProbe::barrelUntil=GetTickCount64()+3000;
                }
                const auto end=WeaponProbe::specialistUntil.load();
                if(end && GetTickCount64()>=end) {
                    WeaponProbe::specialistUntil=0;
                    Logging::Log(std::format("[PARTS] Specialist restored after {} matches",WeaponProbe::testMatches.load()));
                } else if(!end) {
                    const bool glass=DeleteFileW((folder/L"CheckGlass.flag").c_str())!=0;
                    if(glass || DeleteFileW((folder/L"CheckTorso.flag").c_str())) {
                        WeaponProbe::testGlass=glass;
                        WeaponProbe::testMatches=0;
                        WeaponProbe::specialistUntil=GetTickCount64()+3000;
                        Logging::Log(glass?"[PARTS] Specialist glass check":"[PARTS] Specialist torso check");
                    }
                }
                const auto modeFile=folder/L"WeaponTrial.txt";
                if(GetFileAttributesW(modeFile.c_str())!=INVALID_FILE_ATTRIBUTES) {
                    std::ifstream input(modeFile);
                    unsigned mode=0;
                    int x=0,y=0,z=0;
                    if(!(input>>mode) || mode>511)mode=WeaponMotion::TranslationOnly;
                    if((mode&WeaponMotion::FixedPivot) && input>>x>>y>>z &&
                       x>=-50 && x<=50 && y>=-60 && y<=40 && z>=-100 && z<=((mode&WeaponMotion::ModelGrip)?20:0)) {
                        auto packed=WeaponMotion::Pack(x,y,z);
                        if(WeaponMotion::pivotCm.exchange(packed)!=packed)
                            Logging::Log(std::format("[WEAPON] Grip pivot (cm) {} {} {}",x,y,z));
                    }
                    if(WeaponMotion::requestedMode.exchange(mode)!=mode)
                        Logging::Log(std::format("[WEAPON] Trial mode {} requested",mode));
                }
            }
            if(!Runtime::desktopAuditOnly && DeleteFileW((folder/L"TrackWeapon.flag").c_str()))
                WeaponProbe::requested=true;
            if(!Runtime::desktopAuditOnly && DeleteFileW((folder/L"StopWeapon.flag").c_str()))
                WeaponProbe::requested=false;
            if(Runtime::desktopAuditOnly) {
                const auto hide=folder/L"HideParts.txt";
                if(GetFileAttributesW(hide.c_str())!=INVALID_FILE_ATTRIBUTES) {
                    std::ifstream input(hide);
                    const bool started=visibilityProbe.Start(input,GetTickCount64());
                    input.close();
                    if(!DeleteFileW(hide.c_str()))visibilityProbe.deadline=0;
                    Logging::Log(started?"[PARTS] Four-second visibility test requested":"[PARTS] Invalid selection");
                }
                const auto end=visibilityProbe.deadline.load();
                if(end && GetTickCount64()>=end) {
                    visibilityProbe.deadline=0;
                    Logging::Log(std::format("[PARTS] Restored after {} matching draws",visibilityProbe.hits.load()));
                }
            }
            if(Runtime::desktopAuditOnly && DeleteFileW((folder/L"CaptureGrip.flag").c_str()))
                MarkerGeometryAudit::Request(folder/(L"GripGeometry-"+std::to_wstring(GetTickCount64())),true,true);
            if(!Runtime::desktopAuditOnly && DeleteFileW((folder/L"CompareRender.flag").c_str()))
                MarkerGeometryAudit::Request(folder/(L"RenderCamera-"+std::to_wstring(GetTickCount64())),false,false,true);
            const auto weaponFlag=folder/L"CaptureWeaponConstants.flag";
            if(Runtime::desktopAuditOnly && GetFileAttributesW(weaponFlag.c_str())!=INVALID_FILE_ATTRIBUTES &&
               DeleteFileW(weaponFlag.c_str()))
                MarkerGeometryAudit::Request(folder/(L"WeaponConstants-"+std::to_wstring(GetTickCount64())),true);
            const auto markerGeometry=folder/L"CaptureMarkerGeometry.flag";
            if(Runtime::desktopAuditOnly && GetFileAttributesW(markerGeometry.c_str())!=INVALID_FILE_ATTRIBUTES && DeleteFileW(markerGeometry.c_str())) {
                MarkerGeometryAudit::Request(folder/(L"MarkerGeometry-"+std::to_wstring(GetTickCount64())));
                Logging::Log("[MARKER_GEOMETRY] Requested one desktop UI frame; bounded buffer readback may briefly stall");
            }
            const auto markerCamera=folder/L"CaptureMarkerCamera.flag";
            if(GetFileAttributesW(markerCamera.c_str())!=INVALID_FILE_ATTRIBUTES && DeleteFileW(markerCamera.c_str()))MarkerCameraAudit::Request();
            const auto auditMarker=folder/L"CaptureHudPass.flag";
            if(GetFileAttributesW(auditMarker.c_str())!=INVALID_FILE_ATTRIBUTES && DeleteFileW(auditMarker.c_str())) {
                std::lock_guard lock(Runtime::mutex);
                D3DService::RequestHudAudit(folder/(L"HudAudit-"+std::to_wstring(GetTickCount64())+L".csv"));
            }
            const auto previewMarker=folder/L"CaptureHudResult.flag";
            if(Runtime::desktopAuditOnly && GetFileAttributesW(previewMarker.c_str())!=INVALID_FILE_ATTRIBUTES && DeleteFileW(previewMarker.c_str())) {
                std::lock_guard lock(Runtime::mutex);D3DService::RequestHudPreview(folder/(L"HudResult-"+std::to_wstring(GetTickCount64())));
            }
#endif
            const bool mapMenu=GetFileAttributesW((folder/L"DisableMenuInputMapping.flag").c_str())==INVALID_FILE_ATTRIBUTES &&
                (!Runtime::desktopAuditOnly || GetFileAttributesW((folder/L"EnableMenuInputMapping.flag").c_str())!=INVALID_FILE_ATTRIBUTES);
            float menuScale=Runtime::defaultMenuScale;std::ifstream menuFile(folder/L"MenuScale.txt");
            if(menuFile && (!(menuFile>>menuScale)||!std::isfinite(menuScale)||menuScale<.25f||menuScale>1.f))menuScale=Runtime::defaultMenuScale;
            MenuInput::Configure(mapMenu,menuScale);
#ifdef BF2VR_DIAGNOSTICS
            MenuInput::Report();
#endif
            const bool hudEnable=GetFileAttributesW((folder/L"DisableHudTransform.flag").c_str())==INVALID_FILE_ATTRIBUTES &&
                (!Runtime::desktopAuditOnly || GetFileAttributesW((folder/L"EnableHudTransform.flag").c_str())!=INVALID_FILE_ATTRIBUTES);
            { std::lock_guard lock(Runtime::mutex);D3DService::EnableHudTransform(hudEnable); }
#ifdef BF2VR_DIAGNOSTICS
            std::ifstream selectionFile(folder/L"HudSurfaceIndex.txt");
            std::string selectedText=selectionFile ? std::string(std::istreambuf_iterator<char>(selectionFile),{}) : "-1";
            if(selectionFile && selectedText!=lastHudSelection) {
                lastHudSelection=selectedText;std::istringstream input(selectedText);int index=-1;char extra=0;
                if(!(input>>index) || (input>>extra) || index<0 || index>7)index=-1;
                std::lock_guard lock(Runtime::mutex);D3DService::SelectHudSurface(index);
            }
            const auto reloadHud=folder/L"ReloadHudShader.flag";
            if(GetFileAttributesW(reloadHud.c_str())!=INVALID_FILE_ATTRIBUTES && DeleteFileW(reloadHud.c_str())) {
                std::ifstream shaderFile(folder/L"HudTransform.hlsl");
                std::string shaderCode{std::istreambuf_iterator<char>(shaderFile),{}};
                if(!shaderCode.empty() && shaderCode.size()<=65536) {
                    std::lock_guard lock(Runtime::mutex);D3DService::QueueHudShader(shaderCode);
                } else Logging::Log("[HUD_TRANSFORM] Shader missing or exceeds64KiB; previous retained");
            }
#endif
            if(!Runtime::desktopAuditOnly) {
            std::ifstream scaleInput(folder/L"WorldUnitsPerMeter.txt");
            std::string scaleText=scaleInput ? std::string(std::istreambuf_iterator<char>(scaleInput),{}) : "1.075";
            if(scaleText!=lastScaleText) {
                lastScaleText=scaleText;
                if(auto value=ParseWorldUnitsPerMeter(scaleText)) {
                    Runtime::worldUnitsPerMeter=*value;
                    Logging::Log("[SCALE] World units per tracked metre="+std::to_string(*value)+"; rotation/native camera unchanged");
                } else Logging::Log("[SCALE] Invalid WorldUnitsPerMeter.txt; keep previous value (allowed 0.5 to 2.0)");
            }
#ifdef BF2VR_DIAGNOSTICS
            const bool follow=GetFileAttributesW((folder/L"LegacyWorldCamera.flag").c_str())==INVALID_FILE_ATTRIBUTES;
            if(follow != Runtime::followCharacterCamera.load()) {
                std::lock_guard lock(Runtime::mutex);
                Runtime::followCharacterCamera=follow;BF2Service::ResetCameraAnchor();
                Logging::Log(follow ? "[CAMERA] Native camera follow enabled; legacy hand aiming disabled" : "[CAMERA] Legacy absolute headset camera enabled");
            }
            if(traceStart && GetTickCount64()-traceStart>=20000)saveTrace();
            if(!traceStart && GetFileAttributesW((folder/L"PoseTrace.flag").c_str())!=INVALID_FILE_ATTRIBUTES &&
               DeleteFileW((folder/L"PoseTrace.flag").c_str())) {
                BF2Service::StartPoseTrace();
                traceStart=GetTickCount64();
                Logging::Log("[POSE] Recording 20 seconds of camera positions");
            }
#endif
            const auto recenterMarker=folder/L"RecenterCamera.flag";
            if(GetFileAttributesW(recenterMarker.c_str())!=INVALID_FILE_ATTRIBUTES && DeleteFileW(recenterMarker.c_str())) {
                std::lock_guard lock(Runtime::mutex);BF2Service::ResetCameraAnchor(true);
                Logging::Log("[CAMERA] Relative head reference will recenter on the next camera update");
            }
#ifdef BF2VR_DIAGNOSTICS
            const bool nativeFov=GetFileAttributesW((folder/L"HeadsetSubmissionFov.flag").c_str())==INVALID_FILE_ATTRIBUTES;
            if (nativeFov != Runtime::nativeSubmissionFov.load()) {
                std::lock_guard lock(Runtime::mutex);
                Runtime::nativeSubmissionFov=nativeFov;
                Logging::Log(nativeFov ? "[STEREO] Native-generator submission FOV comparison enabled" : "[STEREO] Headset submission FOV restored");
            }
            // One-shot diagnostic. Restore stereo even if the operator disconnects.
            static ULONGLONG repeatUntil=0;
            const auto repeatFlag=folder/L"RepeatLeftView.flag";
            if(GetFileAttributesW(repeatFlag.c_str())!=INVALID_FILE_ATTRIBUTES && DeleteFileW(repeatFlag.c_str()))
                repeatUntil=GetTickCount64()+15000;
            Runtime::repeatLeftView=GetTickCount64()<repeatUntil;
            static ULONGLONG sourceUntil=0;
            const auto sourceFlag=folder/L"TestSource.flag";
            if(GetFileAttributesW(sourceFlag.c_str())!=INVALID_FILE_ATTRIBUTES && DeleteFileW(sourceFlag.c_str()))
                sourceUntil=GetTickCount64()+15000;
            Runtime::sourceTest=GetTickCount64()<sourceUntil;
            Runtime::focusCopy=GetFileAttributesW((folder/L"FocusCopy.flag").c_str())!=INVALID_FILE_ATTRIBUTES;
            if(DeleteFileW((folder/L"EyeTrace.flag").c_str())) {
                std::lock_guard lock(Runtime::mutex);
                D3DService::RequestEyeTrace(folder/(L"EyeTrace-"+std::to_wstring(GetTickCount64())+L".bin"));
            }
            const auto captureMarker=folder/L"CaptureStereo.flag";
            if (GetFileAttributesW(captureMarker.c_str())!=INVALID_FILE_ATTRIBUTES && DeleteFileW(captureMarker.c_str())) {
                std::lock_guard lock(Runtime::mutex);
                D3DService::RequestStereoCapture(folder/(L"StereoCapture-"+std::to_wstring(GetTickCount64())));
            }
            const bool swap = GetFileAttributesW((folder / L"SwapCapturedEyes.flag").c_str()) != INVALID_FILE_ATTRIBUTES;
            if (swap != Runtime::swapCapturedEyes.load()) {
                std::lock_guard lock(Runtime::mutex);
                Runtime::swapCapturedEyes = swap;
                Logging::Log(swap ? "[STEREO] Completed eye images SWAPPED; pose/FOV metadata unchanged" :
                                   "[STEREO] Completed eye images NORMAL; pose/FOV metadata unchanged");
            }
            const bool camera = GetFileAttributesW(captureOnlyFlag.c_str()) == INVALID_FILE_ATTRIBUTES;
            const bool pose = GetFileAttributesW((folder / L"NativePose.flag").c_str()) == INVALID_FILE_ATTRIBUTES;
            const bool projection = GetFileAttributesW((folder / L"NativeProjection.flag").c_str()) == INVALID_FILE_ATTRIBUTES;
            const bool culling = GetFileAttributesW((folder / L"NoForcedCulling.flag").c_str()) == INVALID_FILE_ATTRIBUTES;
            if (camera != Runtime::cameraEnabled.load() ||
                pose != Runtime::poseEnabled.load() || projection != Runtime::projectionEnabled.load() || culling != Runtime::cullingEnabled.load()) {
                std::lock_guard lock(Runtime::mutex);
                BF2Service::RestoreVisualSettings();
                Runtime::cameraEnabled = camera;
                Runtime::poseEnabled = pose;
                Runtime::projectionEnabled = projection;
                Runtime::cullingEnabled = culling;
                Logging::Log(!camera ? "[PERF] MODE=CAPTURE_ONLY; disregard mixed timing window" :
                    "[PERF] MODE=VR_CAMERA; disregard mixed timing window");
            }
#endif
            }
        }
        bool running = false;
        if(!Runtime::desktopAuditOnly) {
            { std::lock_guard lock(Runtime::mutex); if (OpenXRService::xrExiting) break; running = OpenXRService::xrRunning; }
            const auto now=GetTickCount64();
            if(!running)requested=false;
            if(autoSquare && running && !requested && squareSource.windowed &&
                squareSource.state==SquareSource::Idle && !IsIconic(D3DService::gameWindow)) {
                requested=true;
                Logging::Log(squareSource.Request(D3DService::gameWindow,now)
                    ? "[SQUARE] Requested 2160x2160; waiting for engine and DXGI"
                    : "[SQUARE] Keeping current game window dimensions");
            }
            static auto prior=SquareSource::Idle;
            squareSource.Tick(running,now);
            if(prior!=squareSource.state) {
                prior=squareSource.state;
                if(prior==SquareSource::Active) Logging::Log("[SQUARE] Verified engine and DXGI 2160x2160 for four frames");
                if(prior==SquareSource::Restoring) Logging::Log("[SQUARE] Requesting original client dimensions");
                if(prior==SquareSource::Idle) Logging::Log(squareSource.matches>=4 ?
                    "[SQUARE] Client-sized rendering verified" : "[SQUARE] Restore unconfirmed; check video settings");
            }
        }
        Sleep(20);
    }
#ifdef BF2VR_DIAGNOSTICS
    if(traceStart)saveTrace();
#endif
    Shutdown();
    return 0;
}
}
BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        // Keep module and trampolines alive until process exit; no hot FreeLibrary.
        HANDLE thread = CreateThread(nullptr, 0, BF2VR::MainThread, nullptr, 0, nullptr);
        if (thread) CloseHandle(thread);
    }
    return TRUE;
}
