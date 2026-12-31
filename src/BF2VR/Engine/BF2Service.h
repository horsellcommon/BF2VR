// Copyright Ethan Porcaro

// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.

#pragma once
#include <filesystem>
#include <Classes.h>
#include <safetyhook.hpp>
#include <Xinput.h>


namespace BF2VR {

class BF2Service {
 public:
    static int Initialize();
    static bool WeaponPoses(Matrix4& model,Matrix4& muzzle,uintptr_t& equipped,uintptr_t* player=nullptr);
    static bool HudAim(Vec2& output);
    static bool HudReprojection(float* rows);
    static int Uninitialize();
    static void RestoreVisualSettings();
    static void RefreshMainView();

    static void StartWeaponEffects();
    static bool CoolingActive(uintptr_t weapon);
    static bool VentPose(uintptr_t weapon,const Matrix4& grip,Matrix4& source,Matrix4& target);
    static bool FlashTarget(uintptr_t weapon,Vec4 origin,Vec4& target,Vec4& spawn,const Vec4* ahead=nullptr,Vec4* clusterTip=nullptr,bool measured=false,bool ring=false,unsigned* mode=nullptr);
    static bool ShotVisible(uintptr_t weapon,int& color);
    static void PrepareFlashGrip(uintptr_t weapon,const Matrix4& grip);
    static void PublishEffectGrip(uintptr_t weapon,const Matrix4& grip);
#ifdef BF2VR_DIAGNOSTICS
    static void ReportEffects(const std::filesystem::path& folder);
    static void StartPoseTrace();
    static void SavePoseTrace(const std::filesystem::path& path);
#endif
    static void ResetCameraAnchor(bool recenterOnly=false);
    static inline std::atomic<RenderView*> cachedMainView{nullptr};
    static inline uint64_t projectionRevision = 0;
    static inline int projectionEye = -1;
    static inline Matrix4 viewMatrix;
    static inline Matrix4 headCenterMatrix;
    static inline Matrix4 projMatrix;

 private:
    static inline SafetyHookMid earlyViewHook;
    static inline SafetyHookInline projectionHook;
    static RenderView* PrepareCamera(RenderView* view);
    static Matrix4* ProjectionOverride(RenderView* view, Matrix4* output, void* camera);
};

}  // namespace BF2VR
