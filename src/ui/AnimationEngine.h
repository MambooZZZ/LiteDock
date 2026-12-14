#pragma once

#include "app/ConfigManager.h"
#include "core/DockItem.h"
#include <vector>

namespace litedock {

class AnimationEngine {
public:
    // Computes layout geometry and advances scale/bounce animations.
    // Returns true if another frame is needed; false when completely settled (0% CPU idle).
    bool Update(
        std::vector<DockItem>& items,
        const DockConfig& config,
        float windowWidthDip,
        float baselineYDip,
        bool mouseInside,
        float mouseXDip,
        float dtSeconds);

    static void TriggerBounce(DockItem& item, bool launchedNew = true);
    static int HitTest(const std::vector<DockItem>& items, float xDip, float yDip);
    static float ComputeRestingWidthDip(const std::vector<DockItem>& items, const DockConfig& config);
    static float ComputeMaxWidthDip(const std::vector<DockItem>& items, const DockConfig& config);
};

} // namespace litedock
