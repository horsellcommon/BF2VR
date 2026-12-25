#pragma once
#include <atomic>
#include <mutex>

namespace BF2VR {
// Hooks remain resident until process exit. Serialize shared engine/XR state,
// but never hold this lock while calling the original engine camera or Present.
struct Runtime {
    static constexpr float defaultHorizontalScale=1.05f;
    static inline std::atomic<float> horizontalScale{defaultHorizontalScale};
    // Effects page: 0 leaves the game setting alone, 1 disables it.
    static constexpr int defaultEffect(int row) {return row==1 || row==2 || row==4 || row==5 || row==aaRow;}
    static constexpr int aaRow=8;
    static inline std::atomic_bool aaAvailable=false;
    static inline std::atomic_int effects[aaRow+1]{0,defaultEffect(1),defaultEffect(2),0,defaultEffect(4),defaultEffect(5),0,0,defaultEffect(aaRow)};
    static inline std::atomic_int taaPercent{100};
    static inline std::atomic_bool worldAvailable=false,postAvailable=false;
#ifdef BF2VR_DIAGNOSTICS
    static inline std::atomic_bool sourceTest=false;
    static inline std::atomic_bool focusCopy=false;
    static inline std::atomic_bool repeatLeftView=false;
#endif
    static constexpr float defaultCameraFov=105.f;
    static inline std::atomic<float> cameraFov{defaultCameraFov};
    static inline std::recursive_mutex mutex;
    static inline std::atomic_bool enabled = false;
    static inline std::atomic_bool hudAnchorsEnabled=false;
    static inline std::atomic_bool hudMarkerReprojection=true;
#ifdef BF2VR_DIAGNOSTICS
    static inline std::atomic<float> hudTestAimX{0.f},hudTestAimY{0.f};
    static inline std::atomic_bool desktopAuditOnly = false;
#else
    static constexpr bool desktopAuditOnly=false;
#endif
    static inline std::atomic_bool cameraEnabled = true;
    static inline std::atomic_bool visualEnabled = false;
    static inline std::atomic_bool poseEnabled = true;
    static inline std::atomic_bool projectionEnabled = true;
    static inline std::atomic_bool cullingEnabled = true;
#ifdef BF2VR_DIAGNOSTICS
    static inline std::atomic_bool swapCapturedEyes = false;
#endif
    static inline std::atomic_bool nativeSubmissionFov = true;
#ifdef BF2VR_DIAGNOSTICS
    static inline std::atomic_bool followCharacterCamera = true;
#else
    static constexpr bool followCharacterCamera=true;
#endif
#ifdef BF2VR_DIAGNOSTICS
    static inline std::atomic_bool questInputTrace=false;
#endif
    static constexpr float defaultQuestTurnSpeed=1500.f;
    static inline std::atomic<float> questLookSpeed=defaultQuestTurnSpeed;
    static constexpr float defaultMenuScale=.375f;
    static constexpr float defaultHudScale=.4f;
    static inline std::atomic<float> hudScale=defaultHudScale;
    static constexpr float defaultWorldUnits=1.075f;
    static inline std::atomic<float> worldUnitsPerMeter{defaultWorldUnits};
};
}
