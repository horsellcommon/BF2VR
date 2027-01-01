// Copyright Ethan Porcaro

// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.

#include <OpenXRService.h>
#include <ActionsService.h>
#include <Timing.h>
#include <BF2Service.h>
#include <D3DService.h>
#include <Logging.h>
#include <Types.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>
#include <string>
#include <format>
#include <Runtime.h>
#include <VrOptions.h>
#include <wrl/client.h>
namespace BF2VR {
bool OpenXRService::Check(XrResult result, const char* operation) {
    if (XR_FAILED(result)) { Logging::Log(std::string("[OpenXR] ") + operation, result); return false; }
    return true;
}
int OpenXRService::Initialize() {
    Logging::Log("[OpenXR] Entering instance initialization");
    XrInstanceCreateInfo info{XR_TYPE_INSTANCE_CREATE_INFO};
    const char* extensions[]{XR_KHR_D3D11_ENABLE_EXTENSION_NAME};
    info.enabledExtensionCount = 1; info.enabledExtensionNames = extensions;
    info.applicationInfo.apiVersion = XR_API_VERSION_1_0;
    strcpy_s(info.applicationInfo.applicationName, "BF2VR improved");
    Logging::Log("[OpenXR] Calling xrCreateInstance");
    const XrResult instanceResult = xrCreateInstance(&info, &xrInstance);
    Logging::Log("[OpenXR] xrCreateInstance returned", instanceResult);
    if (!Check(instanceResult, "create instance")) return -1;
    XrSystemGetInfo systemInfo{XR_TYPE_SYSTEM_GET_INFO};
    systemInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId system = XR_NULL_SYSTEM_ID;
    if (!Check(xrGetSystem(xrInstance, &systemInfo, &system), "get HMD")) return -1;
    PFN_xrGetD3D11GraphicsRequirementsKHR getRequirements = nullptr;
    if (!Check(xrGetInstanceProcAddr(xrInstance, "xrGetD3D11GraphicsRequirementsKHR",
        reinterpret_cast<PFN_xrVoidFunction*>(&getRequirements)), "load D3D requirements")) return -1;
    XrGraphicsRequirementsD3D11KHR requirements{XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR};
    if (!Check(getRequirements(xrInstance, system, &requirements), "D3D requirements")) return -1;
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC adapterDesc{};
    if (FAILED(D3DService::pDevice->QueryInterface(IID_PPV_ARGS(&dxgiDevice))) ||
        FAILED(dxgiDevice->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&adapterDesc)) ||
        memcmp(&adapterDesc.AdapterLuid, &requirements.adapterLuid, sizeof(LUID)) != 0 ||
        D3DService::pDevice->GetFeatureLevel() < requirements.minFeatureLevel) {
        Logging::Log("[OpenXR] Game device does not meet the runtime GPU requirements"); return -1;
    }
    uint32_t count = 0;
    if (!Check(xrEnumerateEnvironmentBlendModes(xrInstance, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &count, nullptr), "count blend modes") || count == 0) return -1;
    std::vector<XrEnvironmentBlendMode> modes(count);
    if (!Check(xrEnumerateEnvironmentBlendModes(xrInstance, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, count, &count, modes.data()), "get blend modes")) return -1;
    blendMode = std::find(modes.begin(), modes.end(), XR_ENVIRONMENT_BLEND_MODE_OPAQUE) != modes.end() ? XR_ENVIRONMENT_BLEND_MODE_OPAQUE : modes.front();
    XrGraphicsBindingD3D11KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR}; binding.device = D3DService::pDevice;
    XrSessionCreateInfo sessionInfo{XR_TYPE_SESSION_CREATE_INFO}; sessionInfo.next = &binding; sessionInfo.systemId = system;
    if (!Check(xrCreateSession(xrInstance, &sessionInfo, &xrSession), "create session")) return -1;
    Logging::Log("[OpenXR] Session created");
    if (!Check(xrEnumerateViewConfigurationViews(xrInstance, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &count, nullptr), "count views") || count != 2) return -1;
    std::array<XrViewConfigurationView, 2> configs{{{XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW}}};
    if (!Check(xrEnumerateViewConfigurationViews(xrInstance, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &count, configs.data()), "get views")) return -1;
    hudWidth=configs[0].recommendedImageRectWidth;
    hudHeight=configs[0].recommendedImageRectHeight;
    if(hudWidth<=0 || hudHeight<=0)return -1;
    swapchainWidth=hudWidth; swapchainHeight=hudHeight;
    if (!Check(xrEnumerateSwapchainFormats(xrSession, 0, &count, nullptr), "count formats") || count == 0) return -1;
    std::vector<int64_t> formats(count);
    if (!Check(xrEnumerateSwapchainFormats(xrSession, count, &count, formats.data()), "get formats")) return -1;
    int64_t format = 0;
    for (auto candidate : {DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM}) {
        if (std::find(formats.begin(), formats.end(), candidate) != formats.end()) { format = candidate; break; }
    }
    if (!format) { Logging::Log("[OpenXR] No supported RGBA swapchain format"); return -1; }
    swapchainFormat=format;
    for(int i=0;i<3;++i) if(!CreateChain(swapchainWidth,swapchainHeight,swapchains[i],targets[i]))return -1;
    XrReferenceSpaceCreateInfo spaceInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    spaceInfo.poseInReferenceSpace.orientation.w = 1;
    spaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_STAGE;
    XrResult result = xrCreateReferenceSpace(xrSession, &spaceInfo, &xrSpace);
    if (result == XR_ERROR_REFERENCE_SPACE_UNSUPPORTED) {
        spaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
        result = xrCreateReferenceSpace(xrSession, &spaceInfo, &xrSpace);
        Logging::Log("[OpenXR] Using LOCAL tracking space; STAGE is unavailable");
    }
    if (!Check(result, "create tracking space")) return -1;
    spaceInfo.referenceSpaceType=XR_REFERENCE_SPACE_TYPE_VIEW;
    if(XR_FAILED(xrCreateReferenceSpace(xrSession,&spaceInfo,&optionsSpace)))optionsSpace=XR_NULL_HANDLE;
    for (auto& view : views) view = {XR_TYPE_VIEW};
    Logging::Log("[OpenXR] Resources ready; waiting for runtime events on the render thread");
    return 0;
}
bool OpenXRService::CreateChain(int width,int height,XrSwapchain& chain,std::vector<ID3D11RenderTargetView*>& views) {
    XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    info.usageFlags=XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT|XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
    if(&chain!=&swapchains[2])info.usageFlags|=XR_SWAPCHAIN_USAGE_TRANSFER_SRC_BIT;
    info.format=swapchainFormat;info.width=width;info.height=height;
    info.arraySize=info.faceCount=info.mipCount=info.sampleCount=1;
    if(!Check(xrCreateSwapchain(xrSession,&info,&chain),"create swapchain"))return false;
    uint32_t count=0;
    if(!Check(xrEnumerateSwapchainImages(chain,0,&count,nullptr),"count images") || !count)return false;
    std::vector<XrSwapchainImageD3D11KHR> images(count,{XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
    if(!Check(xrEnumerateSwapchainImages(chain,count,&count,reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data())),"get images"))return false;
    D3D11_RENDER_TARGET_VIEW_DESC targetInfo{};
    targetInfo.Format=static_cast<DXGI_FORMAT>(swapchainFormat);
    targetInfo.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;
    for(uint32_t i=0;i<count;++i) {
        ID3D11RenderTargetView* target=nullptr;
        const HRESULT hr=D3DService::pDevice->CreateRenderTargetView(images[i].texture,&targetInfo,&target);
        if(FAILED(hr)) {Logging::Log("[OpenXR] Could not create image target",static_cast<int>(hr));return false;}
        views.push_back(target);
    }
    return true;
}

void OpenXRService::HandleStates() {
    if (!xrInstance) return;
    for (;;) {
        XrEventDataBuffer buffer{XR_TYPE_EVENT_DATA_BUFFER};
        XrResult result = xrPollEvent(xrInstance, &buffer);
        if (result == XR_EVENT_UNAVAILABLE) return;
        if (!Check(result, "poll events")) { xrExiting = true; return; }
        if (buffer.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) { xrExiting = true; xrFocused = false; return; }
        if (buffer.type != XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) continue;
        auto event = reinterpret_cast<XrEventDataSessionStateChanged*>(&buffer);
        if (event->session != xrSession) continue;
        Logging::Log("[OpenXR] Session state", static_cast<int>(event->state));
        xrFocused = event->state == XR_SESSION_STATE_FOCUSED;
        switch (event->state) {
        case XR_SESSION_STATE_READY: {
            if (xrRunning) break;
            XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO}; begin.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            xrRunning = Check(xrBeginSession(xrSession, &begin), "begin session");
            if (xrRunning) Logging::Log("[OpenXR] Session began successfully");
            cycle.Reset(); poseValid = false;
            break;
        }
        case XR_SESSION_STATE_STOPPING:
            if (cycle.begun) EndFrame(false);
            if (xrRunning) Check(xrEndSession(xrSession), "end session");
            xrRunning = false; poseValid = false; ActionsService::ResetInput(); break;
        case XR_SESSION_STATE_EXITING:
        case XR_SESSION_STATE_LOSS_PENDING:
            xrExiting = true; poseValid = false; ActionsService::ResetInput(); break;
        default: break;
        }
        if (!xrFocused) ActionsService::ResetInput();
    }
}
bool OpenXRService::Acquire(int chain) {
    XrSwapchainImageAcquireInfo info{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    XrResult acquireResult;
    { Timing::Scope timer(Timing::AcquireImage); acquireResult = xrAcquireSwapchainImage(swapchains[chain], &info, &imageIndices[chain]); }
    if (!Check(acquireResult, "acquire image")) return false;
    acquired[chain] = true;
    XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO}; wait.timeout = 1000000000; // bounded 1 s
    XrResult result;
    { Timing::Scope timer(Timing::WaitImage); result = xrWaitSwapchainImage(swapchains[chain], &wait); }
    if (result != XR_SUCCESS) { Logging::Log("[OpenXR] Image wait failed or timed out", result); return false; }
    writable[chain] = true;
    return imageIndices[chain] < targets[chain].size();
}
bool OpenXRService::Release(int chain) {
    if (!acquired[chain]) return true;
    if (!writable[chain]) return false; // destroy the session rather than release an unwaited image
    XrSwapchainImageReleaseInfo info{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    if (!Check(xrReleaseSwapchainImage(swapchains[chain], &info), "release image")) return false;
    acquired[chain] = writable[chain] = false;
    return true;
}
bool OpenXRService::PrepareDraw() {
    if(activeTicket) return false;
    if (!xrRunning || xrExiting) return false;
    if (!cycle.begun) {
        XrFrameWaitInfo wait{XR_TYPE_FRAME_WAIT_INFO}; xrFrameState = {XR_TYPE_FRAME_STATE};
        XrResult waitResult;
        { Timing::Scope timer(Timing::WaitFrame); waitResult = xrWaitFrame(xrSession, &wait, &xrFrameState); }
        if (!Check(waitResult, "wait frame")) { xrExiting = true; return false; }
        XrFrameBeginInfo begin{XR_TYPE_FRAME_BEGIN_INFO};
        if (!Check(xrBeginFrame(xrSession, &begin), "begin frame")) { xrExiting = true; return false; }
        cycle.begun = true;
        shouldRender = xrFrameState.shouldRender == XR_TRUE;
        XrViewLocateInfo locate{XR_TYPE_VIEW_LOCATE_INFO};
        locate.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        locate.displayTime = xrFrameState.predictedDisplayTime; locate.space = xrSpace;
        XrViewState state{XR_TYPE_VIEW_STATE}; uint32_t count = 0;
        poseValid = Check(xrLocateViews(xrSession, &locate, &state, 2, &count, views.data()), "locate views") && count == 2 &&
            (state.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT) && (state.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT);
        poseTracked=poseValid && (state.viewStateFlags & XR_VIEW_STATE_POSITION_TRACKED_BIT) &&
            (state.viewStateFlags & XR_VIEW_STATE_ORIENTATION_TRACKED_BIT);
        if (xrFocused) ActionsService::SyncActions(); else ActionsService::ResetInput();
        if (!shouldRender || !poseValid) { EndFrame(false); return false; }
#ifdef BF2VR_DIAGNOSTICS
        // Preserve the actual tracking centre and both swapchains. Change only
        // the rendered eye and its matching submission pose for a complete pair.
        static bool repeating=false;
        const bool requested=Runtime::repeatLeftView.load();
        if(requested!=repeating) {
            repeating=requested;
            Logging::Log(repeating ? "[HISTORY] Repeating left view" : "[HISTORY] Stereo restored");
        }
        repeatPair=repeating;
#endif
        if (!Acquire(2)) { xrExiting = true; return false; }
        const float transparent[4]{};
        D3DService::pContext->ClearRenderTargetView(UITarget(), transparent);
        hud = {XR_TYPE_COMPOSITION_LAYER_QUAD}; hud.space = xrSpace;
        hud.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
        hud.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        hud.subImage.swapchain = swapchains[2]; hud.subImage.imageRect.extent = {hudWidth, hudHeight};
        const int panelWidth=std::min(hudWidth,static_cast<int>(VrOptions::Width));
        const int panelHeight=std::min(hudHeight,static_cast<int>(VrOptions::Height));
        optionsDrawn=optionsSpace && VrOptions::Draw(D3DService::pDevice,D3DService::pContext,
            UITarget(),panelWidth,panelHeight);
        if(optionsDrawn) {
            hud.space=optionsSpace;
            hud.pose={{0,0,0,1},{0,0,-1.15f}};
#ifdef BF2VR_DIAGNOSTICS
            if(VrOptions::WeaponPage())hud.pose.position={-.44f,.22f,-1.15f};
#endif
            if(VrOptions::HandPage())hud.pose.position={VrOptions::RightPage()?-.44f:.44f,.22f,-1.15f};
            hud.size={.86f,.86f*VrOptions::Height/VrOptions::Width};
            hud.subImage.imageRect.extent={panelWidth,panelHeight};
        }
    }
    if (!cycle.acquired) {
        if (!Acquire(cycle.eye)) { xrExiting = true; return false; }
        cycle.acquired = true;
        // Keep both eyes on the same projection path.
        if(cycle.eye==0)aaOffPair=Runtime::effects[Runtime::aaRow].load()!=0;
#ifdef BF2VR_DIAGNOSTICS
        if(cycle.eye==0) {
            const bool source=Runtime::sourceTest && !repeatPair && Runtime::nativeSubmissionFov &&
                !Runtime::swapCapturedEyes && Runtime::cameraEnabled && Runtime::projectionEnabled;
            if(source!=sourcePair) Logging::Log(source ? "[SOURCE] Trial started" : "[SOURCE] Baseline restored");
            sourcePair=source;
            bool focus=Runtime::focusCopy && !sourcePair && !repeatPair && Runtime::nativeSubmissionFov &&
                !Runtime::swapCapturedEyes && swapchainWidth<=16000;
            // Require spare horizontal coverage on the previous pair before cropping.
            for(int i=0;i<2 && focus;++i) {
                const auto& f=nativeFovs[i];
                const float l=std::tan(f.angleLeft),r=std::tan(f.angleRight);
                focus=nativeFovValid[i] && .75f*l+.25f*r < std::tan(views[i].fov.angleLeft)-.04f &&
                    .25f*l+.75f*r > std::tan(views[i].fov.angleRight)+.04f;
            }
            if(focus!=focusPair) Logging::Log(focus ? "[COPY] Centre half active" : "[COPY] Full width restored");
            focusPair=focus;
        }
#endif
        nativeFovValid[cycle.eye]=false;
        auto& projection = projectionViews[cycle.eye]; projection = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
        projection.pose = views[repeatPair ? 0 : cycle.eye].pose; projection.fov = views[repeatPair ? 0 : cycle.eye].fov;
        projection.subImage.swapchain = swapchains[cycle.eye];
        projection.subImage.imageRect.extent = {swapchainWidth, swapchainHeight};
        UpdatePose();
    }
    renderReady = true;
    return true;
}
void OpenXRService::RecordNativeFov(const XrFovf& fov) {
    if (cycle.begun && cycle.acquired) { nativeFovs[cycle.eye]=fov; nativeFovValid[cycle.eye]=true; }
}
void OpenXRService::UpdatePose() {
    if (!poseValid) return;
    ++poseRevision;
    BF2Service::viewMatrix = fromOpenXR(views[repeatPair ? 0 : cycle.eye]);
    XrView center=views[0];
    center.pose.position.x=(views[0].pose.position.x+views[1].pose.position.x)*.5f;
    center.pose.position.y=(views[0].pose.position.y+views[1].pose.position.y)*.5f;
    center.pose.position.z=(views[0].pose.position.z+views[1].pose.position.z)*.5f;
    BF2Service::headCenterMatrix=fromOpenXR(center);
    auto fov = views[repeatPair ? 0 : cycle.eye].fov;
    BF2Service::projMatrix = fromFOV(fov.angleLeft, fov.angleRight, fov.angleUp, fov.angleDown);
}
bool OpenXRService::PreparePair(StereoPair& pair) {
    if(cycle.begun || activeTicket || !PrepareDraw()) return false;
    if(repeatPair || sourcePair || focusPair || !Acquire(1)) {
        if(!repeatPair && !sourcePair && !focusPair) xrExiting=true;
        EndFrame(false);
        return false;
    }
    auto* left=EyeTarget();
    auto* right=targets[1][imageIndices[1]];
    if(!left || !right || left==right) {
        EndFrame(false);
        return false;
    }
    // Both cameras use the runtime's asymmetric FOV for this prediction.
    // Never apply the AER desktop width compensation to a native pair.
    nativeFovValid[0]=nativeFovValid[1]=false;
    projectionViews[1]=projectionViews[0];
    projectionViews[1].pose=views[1].pose;
    projectionViews[1].fov=views[1].fov;
    projectionViews[1].subImage.swapchain=swapchains[1];
    activeTicket=++nextTicket;
    pair={activeTicket,xrFrameState.predictedDisplayTime,views,{left,right}};
    return true;
}

bool OpenXRService::FinishPair(uint64_t ticket,uint64_t simulationFrame,
                               std::array<uint64_t,2> completedFrames,const std::array<XrFovf,2>* sourceFov) {
    if(!activeTicket || ticket!=activeTicket) return false;
    const bool complete=simulationFrame && completedFrames[0]==simulationFrame &&
        completedFrames[1]==simulationFrame && !xrExiting && writable[0] && writable[1];
    nativeFovValid[0]=nativeFovValid[1]=false;
    if(complete && sourceFov) {
        nativeFovs=*sourceFov;
        nativeFovValid[0]=nativeFovValid[1]=true;
        for(unsigned i=0;i<2;++i)projectionViews[i].fov=nativeFovs[i];
    }
    return EndFrame(complete) && complete;
}

bool OpenXRService::FinishEye() {
    if(activeTicket) return false;
    renderReady = false;
    if (!cycle.begun || !cycle.acquired) return false;
    if (!Release(cycle.eye)) { xrExiting = true; return false; }
    if (cycle.ReleaseEye()) return EndFrame(true);
    UpdatePose(); // the engine's next camera update must use the next eye
    return false;
}
bool OpenXRService::EndFrame(bool submit) {
    activeTicket=0;
    renderReady = false;
    bool released = true;
    for (int i = 0; i < 3; ++i) if (!Release(i)) released = false;
    if (!released) { xrExiting = true; return false; }
    if (submit && Runtime::nativeSubmissionFov && nativeFovValid[0] && nativeFovValid[1]) {
        // Apply one angular calibration to both completed images. The HUD is
        // already composited, so its anchors follow the same image coordinates.
        const float scale=Runtime::horizontalScale.load();
        for (int eye=0;eye<2;++eye) {
            auto& f=projectionViews[eye].fov;
            f=nativeFovs[eye];
            if(scale>1.f && scale<=1.30f && !sourcePair && !focusPair && !repeatPair) {
                f.angleLeft=std::atan(scale*std::tan(f.angleLeft));
                f.angleRight=std::atan(scale*std::tan(f.angleRight));
            }
        }
        static float previousWidth=1.f;
        if(previousWidth!=scale) {
            previousWidth=scale;
            Logging::Log(std::format("[WIDTH] Horizontal scale {:.3f}",scale));
        }
    }
#ifdef BF2VR_DIAGNOSTICS
    if(submit && focusPair) {
        // Map the middle half of the original ray interval to the whole texture.
        // Apply even on metadata fallback so the copy and submitted rays agree.
        for(auto& projection:projectionViews) {
            auto& f=projection.fov;
            const float l=std::tan(f.angleLeft),r=std::tan(f.angleRight);
            f.angleLeft=std::atan(.75f*l+.25f*r);
            f.angleRight=std::atan(.25f*l+.75f*r);
        }
    }
    if(submit && Runtime::nativeSubmissionFov && nativeFovValid[0] && nativeFovValid[1]) {
        static auto lastFovLog=Timing::Clock::time_point{};
        if (Timing::Clock::now()-lastFovLog >= std::chrono::seconds(5)) {
            lastFovLog=Timing::Clock::now();
            // Compare the runtime viewing rectangle with the submitted one in
            // tangent space. This excludes lens masks and compositor timewarp.
            if (!repeatPair && !Runtime::swapCapturedEyes) {
                for (int eye=0; eye<2; ++eye) {
                    const auto& requested=views[eye].fov;
                    const auto& sent=projectionViews[eye].fov;
                    auto fraction=[](float a,float b,float c,float d) {
                        const float span=std::tan(d)-std::tan(c);
                        if (!(span>0.f)) return 0.f;
                        return std::max(0.f,std::tan(std::min(b,d))-std::tan(std::max(a,c)))/span;
                    };
                    const float x=fraction(requested.angleLeft,requested.angleRight,sent.angleLeft,sent.angleRight);
                    const float y=fraction(requested.angleDown,requested.angleUp,sent.angleDown,sent.angleUp);
                    Logging::Log(std::format("[FOV_RECT] eye={} runtime=[{:.5f},{:.5f},{:.5f},{:.5f}] submitted_fraction={:.4f}x{:.4f} XR_rect={:.0f}x{:.0f}",
                        eye,requested.angleLeft,requested.angleRight,requested.angleUp,requested.angleDown,
                        x,y,x*swapchainWidth,y*swapchainHeight));
                }
            }
            Logging::Log(std::format("[FOV_AUDIT] Native generator FOV before copy: left=[{:.4f},{:.4f},{:.4f},{:.4f}] right=[{:.4f},{:.4f},{:.4f},{:.4f}]",nativeFovs[0].angleLeft,nativeFovs[0].angleRight,nativeFovs[0].angleUp,nativeFovs[0].angleDown,nativeFovs[1].angleLeft,nativeFovs[1].angleRight,nativeFovs[1].angleUp,nativeFovs[1].angleDown));
        }
    }
    // Diagnostic only: swap the two completed images, preserving each eye's
    // compositor pose/FOV and the original acquire/release ownership.
    for (int eye = 0; eye < 2; ++eye)
        projectionViews[eye].subImage.swapchain = swapchains[Runtime::swapCapturedEyes ? 1-eye : eye];
#endif
    XrCompositionLayerProjection projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    projection.space = xrSpace; projection.viewCount = 2; projection.views = projectionViews.data();
    const XrCompositionLayerBaseHeader* layers[]{reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projection), reinterpret_cast<const XrCompositionLayerBaseHeader*>(&hud)};
    XrFrameEndInfo info{XR_TYPE_FRAME_END_INFO};
    info.displayTime = xrFrameState.predictedDisplayTime; info.environmentBlendMode = blendMode;
    info.layerCount = submit && shouldRender && poseValid ? (optionsDrawn ? 2 : 1) : 0; info.layers = layers;
    XrResult endResult;
    { Timing::Scope timer(Timing::EndXRFrame); endResult = xrEndFrame(xrSession, &info); }
    bool ok = Check(endResult, "end frame");
    cycle.Reset();
    static bool firstSubmission = true;
    if (ok && submit && firstSubmission) { Logging::Log("[OpenXR] First stereo frame submitted successfully"); firstSubmission = false; }
    if (!ok) xrExiting = true;
    return ok;
}
ID3D11RenderTargetView* OpenXRService::EyeTarget() {
    int eye = cycle.eye;
    return writable[eye] && imageIndices[eye] < targets[eye].size() ? targets[eye][imageIndices[eye]] : nullptr;
}
ID3D11RenderTargetView* OpenXRService::UITarget() {
    return writable[2] && imageIndices[2] < targets[2].size() ? targets[2][imageIndices[2]] : nullptr;
}
bool OpenXRService::DestroyChain(XrSwapchain& chain,std::vector<ID3D11RenderTargetView*>& views) {
    for(auto* view:views)view->Release();
    views.clear();
    if(!chain)return true;
    if(!Check(xrDestroySwapchain(chain),"destroy swapchain"))return false;
    chain=XR_NULL_HANDLE;
    return true;
}
bool OpenXRService::DestroySwapchains() {
    bool success=true;
    for(int i=0;i<3;++i)success=DestroyChain(swapchains[i],targets[i]) && success;
    return success;
}
int OpenXRService::Uninitialize() {
    renderReady = false;
    xrFocused = false; poseValid = false; ActionsService::ResetInput();
    if (xrSession && xrRunning) {
        if (cycle.begun) EndFrame(false);
        if (XR_SUCCEEDED(xrRequestExitSession(xrSession))) {
            auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            while (xrRunning && !xrExiting && std::chrono::steady_clock::now() < deadline) {
                HandleStates(); std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }
    }
    ActionsService::Uninitialize();
    VrOptions::Shutdown();
    if(optionsSpace) {xrDestroySpace(optionsSpace);optionsSpace=XR_NULL_HANDLE;}
    optionsDrawn=false;
    if (xrSpace) { xrDestroySpace(xrSpace); xrSpace = XR_NULL_HANDLE; }
    DestroySwapchains();
    if (xrSession) { xrDestroySession(xrSession); xrSession = XR_NULL_HANDLE; }
    swapchains.fill(XR_NULL_HANDLE);
    if (xrInstance) { xrDestroyInstance(xrInstance); xrInstance = XR_NULL_HANDLE; }
    acquired.fill(false); writable.fill(false); cycle.Reset(); xrRunning = false;
    return 0;
}
}
