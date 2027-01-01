#include "RendererApi.h"
#include "FrameBlitter.h"
#include <memory>
namespace BF2VR {
static std::unique_ptr<FrameBlitter> renderer;
static HRESULT Init(ID3D11Device* d,ID3D11DeviceContext* c) {
    if(!d || !c)return E_INVALIDARG;
    renderer=std::make_unique<FrameBlitter>();
    return renderer->Initialize(d,c);
}
static HRESULT Copy(const EyeCopy* p) {
    if(!renderer || !p)return E_INVALIDARG;
    return renderer->Copy(p->source,p->format,p->output,p->width,p->height,1.f,nullptr,p->focus,p->eye);
}
static void Stop(){renderer.reset();}
extern "C" __declspec(dllexport) const RendererApi* BF2VRRenderer() {
    static const RendererApi api{1,Init,Copy,Stop};
    return &api;
}
}
