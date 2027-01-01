// Exercises production OpenXRService with a strict fake XR runtime and real
// software D3D11 textures. No game, injection, HMD, or installed XR runtime.
#include <OpenXRService.h>
#include <BF2Service.h>
static bool expectRepeat=false;
static float expectedLeft=-.8f;
#include <ActionsService.h>
#include <D3DService.h>
#include <Logging.h>
#include <Runtime.h>
#include <VrOptions.h>
#include <deque>
#include <iostream>
#include <stdexcept>
#include <wrl/client.h>
using namespace BF2VR;
namespace {
struct Chain {
    ID3D11Texture2D* texture = nullptr;
    bool acquired = false, waited = false;
    int index = 0;
} chains[6];
std::deque<XrSessionState> events;
int nextChain = 0, failures = 0, frames = 0, layers = 0, resetCalls = 0;
bool running = false, begun = false, render = true, tracking = true;
bool failFormats = false, failAcquire = false, failWait = false, failBegin = false;
bool stageSupported = true;
uint32_t rightEyeMaxWidth=40;
bool showOptions=false;
bool expectedNativeFov = false;
std::vector<int> releases;
void require(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
XrResult protocol(bool valid) { if (!valid) { ++failures; return XR_ERROR_CALL_ORDER_INVALID; } return XR_SUCCESS; }
Chain& chain(XrSwapchain handle) { return chains[reinterpret_cast<uintptr_t>(handle)-10]; }
XrResult XRAPI_CALL requirements(XrInstance, XrSystemId, XrGraphicsRequirementsD3D11KHR* out) {
    Microsoft::WRL::ComPtr<IDXGIDevice> device;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC desc{};
    D3DService::pDevice->QueryInterface(IID_PPV_ARGS(&device)); device->GetAdapter(&adapter); adapter->GetDesc(&desc);
    out->adapterLuid = desc.AdapterLuid; out->minFeatureLevel = D3D_FEATURE_LEVEL_11_0; return XR_SUCCESS;
}
void reset() {
    showOptions=false;rightEyeMaxWidth=40;
    events.clear(); nextChain = 0; running = begun = false;
    render = tracking = stageSupported = true;
    failFormats = failAcquire = failWait = failBegin = false;
    releases.clear();
    OpenXRService::xrExiting = false;
}
void ready() { events.push_back(XR_SESSION_STATE_READY); events.push_back(XR_SESSION_STATE_FOCUSED); OpenXRService::HandleStates(); }
}
namespace BF2VR {
void Logging::Log(const std::string& text, int code) { std::cout << text << " (" << code << ")\n"; }
void ActionsService::ResetInput() { ++resetCalls; }
static int syncCount=0;
void ActionsService::SyncActions() {++syncCount;}
void ActionsService::Uninitialize() {}
bool VrOptions::Draw(ID3D11Device*,ID3D11DeviceContext*,ID3D11RenderTargetView*,UINT,UINT) {return showOptions;}
#ifdef BF2VR_DIAGNOSTICS
bool VrOptions::WeaponPage(){return false;}
#endif
bool VrOptions::RightPage(){return false;}
bool VrOptions::HandPage(){return false;}
void VrOptions::Shutdown() {}
}
extern "C" {
XRAPI_ATTR XrResult XRAPI_CALL xrCreateInstance(const XrInstanceCreateInfo*, XrInstance* out) { *out = reinterpret_cast<XrInstance>(1); return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL xrDestroyInstance(XrInstance) { return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL xrGetInstanceProcAddr(XrInstance, const char*, PFN_xrVoidFunction* out) { *out = reinterpret_cast<PFN_xrVoidFunction>(requirements); return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL xrGetSystem(XrInstance, const XrSystemGetInfo*, XrSystemId* out) { *out = 1; return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateEnvironmentBlendModes(XrInstance, XrSystemId, XrViewConfigurationType, uint32_t capacity, uint32_t* count, XrEnvironmentBlendMode* out) { *count = 2; if (capacity) { out[0] = XR_ENVIRONMENT_BLEND_MODE_OPAQUE; out[1] = XR_ENVIRONMENT_BLEND_MODE_ADDITIVE; } return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL xrCreateSession(XrInstance, const XrSessionCreateInfo*, XrSession* out) { *out = reinterpret_cast<XrSession>(2); return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL xrDestroySession(XrSession) { running = begun = false; return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateViewConfigurationViews(XrInstance, XrSystemId, XrViewConfigurationType, uint32_t capacity, uint32_t* count, XrViewConfigurationView* out) {
    *count = 2; if (capacity) for (int i = 0; i < 2; ++i) { out[i].recommendedImageRectWidth = 32; out[i].recommendedImageRectHeight = 32; out[i].maxImageRectWidth = i ? rightEyeMaxWidth : 64; out[i].maxImageRectHeight = 64; } return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateSwapchainFormats(XrSession, uint32_t capacity, uint32_t* count, int64_t* out) { if (failFormats) return XR_ERROR_RUNTIME_FAILURE; *count = 1; if (capacity) *out = DXGI_FORMAT_R8G8B8A8_UNORM; return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL xrCreateSwapchain(XrSession, const XrSwapchainCreateInfo* info, XrSwapchain* out) {
    nextChain=0;
    while(nextChain<6 && chains[nextChain].texture)++nextChain;
    if(nextChain==6)return XR_ERROR_RUNTIME_FAILURE;
    auto& item = chains[nextChain]; item = {};
    D3D11_TEXTURE2D_DESC desc{}; desc.Width = info->width; desc.Height = info->height; desc.MipLevels = desc.ArraySize = 1;
    desc.Format = static_cast<DXGI_FORMAT>(info->format); desc.SampleDesc.Count = 1; desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (FAILED(D3DService::pDevice->CreateTexture2D(&desc, nullptr, &item.texture))) return XR_ERROR_RUNTIME_FAILURE;
    *out = reinterpret_cast<XrSwapchain>(static_cast<uintptr_t>(10 + nextChain++)); return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrDestroySwapchain(XrSwapchain handle) { auto& item = chain(handle); if (item.texture) item.texture->Release(); item = {}; return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateSwapchainImages(XrSwapchain handle, uint32_t capacity, uint32_t* count, XrSwapchainImageBaseHeader* out) {
    *count = 3; if (capacity) for (int i = 0; i < 3; ++i) reinterpret_cast<XrSwapchainImageD3D11KHR*>(out)[i].texture = chain(handle).texture; return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrCreateReferenceSpace(XrSession, const XrReferenceSpaceCreateInfo* info, XrSpace* out) { if (!stageSupported && info->referenceSpaceType == XR_REFERENCE_SPACE_TYPE_STAGE) return XR_ERROR_REFERENCE_SPACE_UNSUPPORTED; *out = reinterpret_cast<XrSpace>(3); return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL xrDestroySpace(XrSpace) { return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL xrPollEvent(XrInstance, XrEventDataBuffer* out) {
    if (events.empty()) return XR_EVENT_UNAVAILABLE;
    auto event = reinterpret_cast<XrEventDataSessionStateChanged*>(out);
    event->type = XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED; event->session = reinterpret_cast<XrSession>(2); event->state = events.front(); events.pop_front(); return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrBeginSession(XrSession, const XrSessionBeginInfo*) { if (failBegin) return XR_ERROR_RUNTIME_FAILURE; running = true; return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL xrEndSession(XrSession) { auto result = protocol(running && !begun); running = false; return result; }
XRAPI_ATTR XrResult XRAPI_CALL xrRequestExitSession(XrSession) { events.push_back(XR_SESSION_STATE_STOPPING); return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL xrWaitFrame(XrSession, const XrFrameWaitInfo*, XrFrameState* out) {
    if (XR_FAILED(protocol(running && !begun))) return XR_ERROR_CALL_ORDER_INVALID;
    out->predictedDisplayTime = 1000000 + frames; out->shouldRender = render; return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrBeginFrame(XrSession, const XrFrameBeginInfo*) { auto result = protocol(running && !begun); begun = true; return result; }
XRAPI_ATTR XrResult XRAPI_CALL xrLocateViews(XrSession, const XrViewLocateInfo*, XrViewState* state, uint32_t, uint32_t* count, XrView* out) {
    *count = 2; state->viewStateFlags = tracking ? XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT : 0;
    for (int i = 0; i < 2; ++i) { out[i].pose.orientation.w = 1; out[i].pose.position.x = i ? .03f : -.03f; out[i].fov = {-.7f+.1f*i,.7f+.1f*i,.7f,-.7f}; } return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrAcquireSwapchainImage(XrSwapchain handle, const XrSwapchainImageAcquireInfo*, uint32_t* index) {
    if (failAcquire) return XR_ERROR_RUNTIME_FAILURE;
    auto& item = chain(handle); auto result = protocol(begun && !item.acquired); item.acquired = true; item.waited = false;
    // Deliberately give HUD and eye different indices.
    *index = reinterpret_cast<uintptr_t>(handle) == 12 ? 2 : item.index++ % 2; return result;
}
XRAPI_ATTR XrResult XRAPI_CALL xrWaitSwapchainImage(XrSwapchain handle, const XrSwapchainImageWaitInfo*) {
    auto& item = chain(handle); if (failWait) return XR_TIMEOUT_EXPIRED;
    auto result = protocol(item.acquired && !item.waited); item.waited = true; return result;
}
XRAPI_ATTR XrResult XRAPI_CALL xrReleaseSwapchainImage(XrSwapchain handle, const XrSwapchainImageReleaseInfo*) {
    auto& item = chain(handle); auto result = protocol(item.acquired && item.waited);
    item.acquired = item.waited = false; releases.push_back(static_cast<int>(reinterpret_cast<uintptr_t>(handle)-10)); return result;
}
XRAPI_ATTR XrResult XRAPI_CALL xrEndFrame(XrSession, const XrFrameEndInfo* info) {
    auto result = protocol(begun && !chains[0].acquired && !chains[1].acquired && !chains[2].acquired);
    if (info->layerCount) {
        const auto* layer = reinterpret_cast<const XrCompositionLayerProjection*>(info->layers[0]);
        for (int eye=0; eye<2; ++eye) {
            if(expectedNativeFov && Runtime::horizontalScale>1.f) {
                const auto& f=layer->views[eye].fov;
                require(f.angleUp==.6f && f.angleDown==-.6f && std::abs(f.angleRight+expectedLeft)<1e-5f,
                        "width preserves height and centred stereo");
            }
#ifdef BF2VR_DIAGNOSTICS
            const int image = Runtime::swapCapturedEyes ? 1-eye : eye;
#else
            const int image=eye;
#endif
            require(layer->views[eye].subImage.swapchain == reinterpret_cast<XrSwapchain>(static_cast<uintptr_t>(10+image)), "submitted image routing");
            require(layer->views[eye].pose.position.x == (eye && !expectRepeat ? .03f : -.03f) &&
                    layer->views[eye].fov.angleLeft == (expectedNativeFov ? expectedLeft : -.7f+.1f*(expectRepeat ? 0 : eye)),
                    "eye pose and asymmetric FOV stay with compositor eye");
        }
    }
    begun = false; ++frames; layers = info->layerCount; return result;
}
}
int main() {
    try {
        require(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
            &D3DService::pDevice, nullptr, &D3DService::pContext)), "software D3D11 device");
        reset(); require(OpenXRService::Initialize()==0 && OpenXRService::swapchainWidth==32 && OpenXRService::swapchainHeight==32, "recommended eye size");
        D3D11_TEXTURE2D_DESC hudSize{};chains[2].texture->GetDesc(&hudSize);
        require(hudSize.Width==32 && hudSize.Height==32, "separate HUD swapchain stays at recommended size");
        OpenXRService::Uninitialize();
        reset();require(OpenXRService::Initialize()==0,"paired setup");ready();
        {
            OpenXRService::StereoPair pair{};
            const int before=frames, inputs=syncCount;
            require(OpenXRService::PreparePair(pair) && pair.outputs[0]!=pair.outputs[1] &&
                pair.cameras[0].pose.position.x<pair.cameras[1].pose.position.x &&
                pair.cameras[0].fov.angleLeft!=pair.cameras[1].fov.angleLeft &&
                chains[0].waited && chains[1].waited,"two independent writable views");
            require(!OpenXRService::FinishEye() && !OpenXRService::PrepareDraw() &&
                !OpenXRService::PreparePair(pair),"no AER interleaving");
            auto old=pair.ticket;
            require(OpenXRService::FinishPair(old,15,{15,15}) && frames==before+1 &&
                syncCount==inputs+1 && layers==1,"one update and submission per pair");
            std::array<XrFovf,2> framing{};
            expectedLeft=std::atan(1.05f*std::tan(-.8f));
            framing.fill({-.8f,.8f,.6f,-.6f});
            expectedNativeFov=true;
            require(OpenXRService::PreparePair(pair) && OpenXRService::FinishPair(pair.ticket,16,{16,16},&framing)
                && layers==1,"pair uses rendered source framing");
            expectedNativeFov=false;
            require(OpenXRService::PreparePair(pair) && !OpenXRService::FinishPair(old,15,{15,15}) &&
                begun && !OpenXRService::FinishPair(pair.ticket,16,{16,15}) &&
                !begun && layers==0,"stale callback ignored and mixed simulation discarded");
            require(OpenXRService::PreparePair(pair) && !OpenXRService::FinishPair(pair.ticket,17,{17,0}) &&
                !begun && layers==0,"incomplete pair discarded");
            require(OpenXRService::PrepareDraw() && !OpenXRService::FinishEye() &&
                OpenXRService::PrepareDraw() && OpenXRService::FinishEye(),"resume AER");
        }
        OpenXRService::Uninitialize();
        reset();require(OpenXRService::Initialize()==0,"options overlay setup");ready();
        showOptions=true;
        require(OpenXRService::PrepareDraw() && !OpenXRService::FinishEye() &&
                OpenXRService::PrepareDraw() && OpenXRService::FinishEye() && layers==2,
                "options quad submits alongside projection");
        showOptions=false;
        require(OpenXRService::PrepareDraw() && !OpenXRService::FinishEye() &&
                OpenXRService::PrepareDraw() && OpenXRService::FinishEye() && layers==1,
                "closing options restores projection-only submission");
        OpenXRService::Uninitialize();
        reset(); stageSupported = false;
        require(OpenXRService::Initialize() == 0, "STAGE to LOCAL fallback and multi-mode enumeration");
        ready(); require(OpenXRService::xrRunning && OpenXRService::xrFocused, "READY then FOCUSED");
        for (int i = 0; i < 10; ++i) {
            require(OpenXRService::PrepareDraw(), "prepare left");
            require(OpenXRService::EyeTarget() && OpenXRService::UITarget(), "separate image indices");
            require(!OpenXRService::FinishEye(), "left is not a complete stereo frame");
            require(OpenXRService::PrepareDraw(), "prepare right");
            require(OpenXRService::FinishEye(), "complete stereo frame");
            require(layers == 1, "projection only during gameplay");
        }
        require(OpenXRService::aaOffPair,"AA off by default");
        require(OpenXRService::PrepareDraw() && OpenXRService::aaOffPair,"AA off on left eye");
        Runtime::effects[Runtime::aaRow]=0;
        require(!OpenXRService::FinishEye() && OpenXRService::PrepareDraw() &&
                OpenXRService::aaOffPair && OpenXRService::FinishEye(),"AA stable through right eye");
        require(OpenXRService::PrepareDraw() && !OpenXRService::aaOffPair &&
                !OpenXRService::FinishEye() && OpenXRService::PrepareDraw() &&
                OpenXRService::FinishEye(),"AA restored for next pair");
#ifdef BF2VR_DIAGNOSTICS
        for(bool repeat : {true,false}) {
            expectRepeat=repeat;
            Runtime::repeatLeftView=repeat;
            require(OpenXRService::PrepareDraw(),"history left");
            auto left=BF2Service::projMatrix.z.x;
            Runtime::repeatLeftView=!repeat;
            require(!OpenXRService::FinishEye() && OpenXRService::PrepareDraw(),"history right");
            require(BF2Service::viewMatrix.o.x==(repeat ? -.03f : .03f) &&
                    BF2Service::headCenterMatrix.o.x==0 &&
                    (BF2Service::projMatrix.z.x==left)==repeat,"history pair stable across toggle");
            require(OpenXRService::FinishEye(),"history submit");
        }
        Runtime::repeatLeftView=false;
        for (bool swapped : {true, false}) {
            Runtime::swapCapturedEyes = swapped;
            require(OpenXRService::PrepareDraw(), "swap diagnostic left acquire");
            require(!OpenXRService::FinishEye(), "swap diagnostic left release");
            require(OpenXRService::PrepareDraw(), "swap diagnostic right acquire");
            require(OpenXRService::FinishEye(), "swap diagnostic pair submits");
        }
#endif
        require(Runtime::horizontalScale==1.05f,"calibrated startup width");
        expectedLeft=std::atan(1.05f*std::tan(-.8f));
        Runtime::nativeSubmissionFov=true; expectedNativeFov=true;
        require(OpenXRService::PrepareDraw(), "native FOV pair left");
        OpenXRService::RecordNativeFov({-.8f,.8f,.6f,-.6f});
        require(!OpenXRService::FinishEye(), "native FOV left release");
        require(OpenXRService::PrepareDraw(), "native FOV pair right");
        OpenXRService::RecordNativeFov({-.8f,.8f,.6f,-.6f});
        require(OpenXRService::FinishEye(), "native FOV pair submit");
        for(float width:{1.05f,1.30f,1.f}) {
            Runtime::horizontalScale=width;
            expectedLeft=width==1.f ? -.8f : std::atan(width*std::tan(-.8f));
            require(OpenXRService::PrepareDraw(),"width left");
            OpenXRService::RecordNativeFov({-.8f,.8f,.6f,-.6f});
            require(!OpenXRService::FinishEye() && OpenXRService::PrepareDraw(),"width right");
            OpenXRService::RecordNativeFov({-.8f,.8f,.6f,-.6f});
            require(OpenXRService::FinishEye(),"width pair");
        }
#ifdef BF2VR_DIAGNOSTICS
        expectedLeft=-1.26f;
        Runtime::focusCopy=true;
        for(int pass=0;pass<3;++pass) {
            require(OpenXRService::PrepareDraw() && OpenXRService::focusPair==(pass==1),"crop needs wide previous pair");
            expectedLeft=pass==1 ? std::atan(-.5f*std::tan(1.26f)) : -1.26f;
            OpenXRService::RecordNativeFov({-1.26f,1.26f,.9f,-.9f});
            if(pass==1)Runtime::focusCopy=false;
            require(!OpenXRService::FinishEye() && OpenXRService::PrepareDraw() && OpenXRService::focusPair==(pass==1),"crop stable for pair");
            OpenXRService::RecordNativeFov({-1.26f,1.26f,.9f,-.9f});
            require(OpenXRService::FinishEye(),"crop submit");
        }
#endif
        expectedLeft=-.8f;
        expectedNativeFov=false;
        require(OpenXRService::PrepareDraw(), "fresh pair fallback left");
        OpenXRService::RecordNativeFov({-.8f,.8f,.6f,-.6f});
        require(!OpenXRService::FinishEye(), "fallback left release");
        require(OpenXRService::PrepareDraw(), "fallback right without native record");
        require(OpenXRService::FinishEye(), "incomplete native FOV pair keeps headset metadata");
        Runtime::nativeSubmissionFov=false;
        for (size_t i = 0; i < releases.size(); i += 3) require(releases[i] == 0 && releases[i+1] == 1 && releases[i+2] == 2, "release left then right then HUD");
        events.push_back(XR_SESSION_STATE_VISIBLE); OpenXRService::HandleStates();
        require(!OpenXRService::xrFocused && resetCalls > 0, "focus loss clears input");
        events.push_back(XR_SESSION_STATE_STOPPING); OpenXRService::HandleStates();
        require(!OpenXRService::xrRunning && !OpenXRService::PrepareDraw(), "stopped session does not render");
        ready(); require(OpenXRService::xrRunning, "session restarts after stop");
        render = false; require(!OpenXRService::PrepareDraw() && layers == 0, "shouldRender false submits no layers");
        render = true; tracking = false; require(!OpenXRService::PrepareDraw() && layers == 0, "invalid tracking submits no layers");
        tracking = true; require(OpenXRService::PrepareDraw(), "begin frame before stop");
        events.push_back(XR_SESSION_STATE_STOPPING); OpenXRService::HandleStates();
        require(!OpenXRService::xrRunning && !begun, "stop closes partial stereo frame");
        OpenXRService::Uninitialize(); OpenXRService::Uninitialize();
        reset(); failFormats = true; require(OpenXRService::Initialize() != 0, "format error propagated"); OpenXRService::Uninitialize();
        reset(); require(OpenXRService::Initialize() == 0, "reinitialize after failure"); failBegin = true; ready();
        require(!OpenXRService::xrRunning, "failed begin never marks running"); OpenXRService::Uninitialize();
        reset(); require(OpenXRService::Initialize() == 0, "acquire failure setup"); ready(); failAcquire = true;
        require(!OpenXRService::PrepareDraw() && OpenXRService::xrExiting, "acquire failure stops submission"); OpenXRService::Uninitialize();
        reset(); require(OpenXRService::Initialize() == 0, "timeout setup"); ready(); failWait = true;
        require(!OpenXRService::PrepareDraw() && OpenXRService::xrExiting, "timeout stops submission"); OpenXRService::Uninitialize();
        require(failures == 0, "no invalid runtime call ordering");
        D3DService::pContext->ClearState(); D3DService::pContext->Release(); D3DService::pDevice->Release();
        std::cout << "XR lifecycle regression scenarios passed\n"; return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
