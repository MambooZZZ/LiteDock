#include "ui/AnimationEngine.h"

#include <algorithm>
#include <cmath>

namespace litedock {

namespace {
constexpr float kPi = 3.1415926535f;
constexpr float kSeparatorWidthDip = 18.0f;
constexpr float kEnterDurationSec = 0.28f;
constexpr float kExitDurationSec = 0.22f;

float EaseOutCubic(float t) {
    float inv = 1.0f - std::clamp(t, 0.0f, 1.0f);
    return 1.0f - inv * inv * inv;
}

float EaseOutBackSoft(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    // Gentle ~4% overshoot for subtle polish without visual shake
    constexpr float c1 = 0.85f;
    constexpr float c3 = c1 + 1.0f;
    float u = t - 1.0f;
    return 1.0f + c3 * u * u * u + c1 * u * u;
}
} // namespace

void AnimationEngine::TriggerBounce(DockItem& item, bool launchedNew) {
    item.bounceTime = 0.0f;
    item.bounceOffset = 0.0f;
    if (launchedNew) {
        item.bounceDuration = 0.44f;
        item.bounceHeight = 10.5f;
        item.bounceCount = 2;
    } else {
        // Crisp single hop for activating an already-running app / start menu / tray
        item.bounceDuration = 0.24f;
        item.bounceHeight = 7.5f;
        item.bounceCount = 1;
    }
}

float AnimationEngine::ComputeRestingWidthDip(const std::vector<DockItem>& items, const DockConfig& config) {
    if (items.empty()) return 120.0f;
    float total = 0.0f;
    for (size_t i = 0; i < items.size(); ++i) {
        total += (items[i].kind == DockItemKind::Separator) ? kSeparatorWidthDip : config.iconSize;
        if (i + 1 < items.size()) total += config.iconSpacing;
    }
    return total;
}

float AnimationEngine::ComputeMaxWidthDip(const std::vector<DockItem>& items, const DockConfig& config) {
    float resting = ComputeRestingWidthDip(items, config);
    float maxExtra = std::max(0.0f, config.magnifiedSize - config.iconSize);
    // Reserve smooth expansion padding on both sides for Gaussian magnification wave
    return resting + maxExtra * 4.5f + 48.0f;
}

bool AnimationEngine::Update(
    std::vector<DockItem>& items,
    const DockConfig& config,
    float windowWidthDip,
    float baselineYDip,
    bool mouseInside,
    float mouseXDip,
    float dtSeconds) {

    if (items.empty()) return false;

    const float clampedDt = std::clamp(dtSeconds, 0.001f, 0.05f);
    const float maxScale = std::max(1.0f, config.magnifiedSize / std::max(16.0f, config.iconSize));
    const float stepUnit = config.iconSize + config.iconSpacing;
    // Narrow wave radius: focused icon scales fully, immediate left/right neighbors grow only slightly,
    // and icons 2+ slots away remain completely untouched.
    const float waveRadius = stepUnit * 1.55f;

    // 1. Compute unmagnified slot centers (weighted by enter/exit slotFactor so magnification wave
    //    tracks sliding icons smoothly during app open/close transitions without feedback jitter)
    float restingTotal = 0.0f;
    for (size_t i = 0; i < items.size(); ++i) {
        if (items[i].kind == DockItemKind::Separator) {
            restingTotal += kSeparatorWidthDip;
            if (i + 1 < items.size()) restingTotal += config.iconSpacing;
        } else {
            float sf = (items[i].enterProgress >= 1.0f) ? 1.0f : EaseOutCubic(items[i].enterProgress);
            restingTotal += config.iconSize * sf;
            if (i + 1 < items.size()) restingTotal += config.iconSpacing * sf;
        }
    }
    float cursorX = (windowWidthDip - restingTotal) * 0.5f;

    bool anyAnimating = false;
    // Snappier exponential damping for crisp, responsive feel
    const float smoothFactor = 1.0f - std::exp(-clampedDt * 36.0f);

    for (size_t idx = 0; idx < items.size(); ++idx) {
        auto& item = items[idx];
        float sf = (item.kind == DockItemKind::Separator || item.enterProgress >= 1.0f)
                       ? 1.0f
                       : EaseOutCubic(item.enterProgress);
        float baseW = ((item.kind == DockItemKind::Separator) ? kSeparatorWidthDip : config.iconSize) * sf;
        float restCenterX = cursorX + baseW * 0.5f;
        cursorX += baseW + ((idx + 1 < items.size()) ? (config.iconSpacing * sf) : 0.0f);

        if (item.kind == DockItemKind::Separator) {
            item.targetScale = 1.0f;
            item.currentScale = 1.0f;
            item.bounceOffset = 0.0f;
            continue;
        }

        if (mouseInside && maxScale > 1.001f) {
            float dist = std::abs(mouseXDip - restCenterX);
            if (dist < waveRadius) {
                float raisedCos = 0.5f * (1.0f + std::cos(kPi * dist / waveRadius));
                float t = std::pow(raisedCos, 1.35f);
                item.targetScale = 1.0f + (maxScale - 1.0f) * t;
            } else {
                item.targetScale = 1.0f;
            }
        } else {
            item.targetScale = 1.0f;
        }

        float diff = item.targetScale - item.currentScale;
        if (std::abs(diff) < 0.003f) {
            item.currentScale = item.targetScale;
        } else {
            item.currentScale += diff * smoothFactor;
            anyAnimating = true;
        }

        // Smooth enter / exit animation for dynamic running apps
        if (item.isExiting) {
            if (item.enterProgress > 0.0f) {
                item.enterProgress = std::max(0.0f, item.enterProgress - clampedDt / kExitDurationSec);
                if (item.enterProgress > 0.0f) {
                    anyAnimating = true;
                }
            }
            item.drawAlpha = std::clamp(item.enterProgress * 1.25f, 0.0f, 1.0f);
            item.targetScale = 1.0f;
            item.currentScale = 1.0f;
        } else {
            if (item.enterProgress < 1.0f) {
                item.enterProgress = std::min(1.0f, item.enterProgress + clampedDt / kEnterDurationSec);
                if (item.enterProgress < 1.0f) {
                    anyAnimating = true;
                }
            }
            item.drawAlpha = (item.enterProgress >= 1.0f) ? 1.0f : std::clamp(item.enterProgress * 1.45f, 0.0f, 1.0f);
        }

        // Launch / click bounce animation
        if (item.bounceTime >= 0.0f) {
            item.bounceTime += clampedDt;
            float dur = std::max(0.10f, item.bounceDuration);
            if (item.bounceTime >= dur) {
                item.bounceTime = -1.0f;
                item.bounceOffset = 0.0f;
            } else {
                float p = item.bounceTime / dur;
                float decay = (item.bounceCount > 1) ? std::exp(-p * 1.8f) : 1.0f;
                item.bounceOffset = std::abs(std::sin(p * kPi * static_cast<float>(item.bounceCount))) * decay * item.bounceHeight;
                anyAnimating = true;
            }
        } else {
            item.bounceOffset = 0.0f;
        }

        // Attention flash animation (subtle breathing scale + indicator pulse)
        if (item.isFlashing) {
            item.flashPhase += clampedDt * 5.2f;
            if (item.flashPhase > 2.0f * kPi) item.flashPhase -= 2.0f * kPi;
            anyAnimating = true;
        } else {
            item.flashPhase = 0.0f;
        }
    }

    // 2. Layout actual magnified positions centered inside the window (IconShift + smooth slot expansion)
    float totalDrawW = 0.0f;
    std::vector<float> slotWidths(items.size(), 0.0f);
    std::vector<float> slotSpacings(items.size(), 0.0f);

    for (size_t i = 0; i < items.size(); ++i) {
        if (items[i].kind == DockItemKind::Separator) {
            slotWidths[i] = kSeparatorWidthDip;
            items[i].drawSize = kSeparatorWidthDip;
            slotSpacings[i] = (i + 1 < items.size()) ? config.iconSpacing : 0.0f;
        } else {
            float slotFactor = (items[i].enterProgress >= 1.0f) ? 1.0f : EaseOutCubic(items[i].enterProgress);
            float popScale = 1.0f;
            if (items[i].enterProgress < 1.0f) {
                popScale = items[i].isExiting
                               ? (0.25f + 0.75f * EaseOutCubic(items[i].enterProgress))
                               : (0.35f + 0.65f * EaseOutBackSoft(items[i].enterProgress));
            }
            float flashPulse = items[i].isFlashing
                                   ? (1.0f + 0.055f * (0.5f + 0.5f * std::sin(items[i].flashPhase)))
                                   : 1.0f;
            float baseMagnified = config.iconSize * items[i].currentScale;
            slotWidths[i] = baseMagnified * slotFactor;
            items[i].drawSize = std::max(1.0f, baseMagnified * popScale * flashPulse);
            slotSpacings[i] = (i + 1 < items.size()) ? (config.iconSpacing * slotFactor) : 0.0f;
        }
        totalDrawW += slotWidths[i] + slotSpacings[i];
    }

    float drawX = (windowWidthDip - totalDrawW) * 0.5f;
    for (size_t i = 0; i < items.size(); ++i) {
        auto& item = items[i];
        if (item.kind == DockItemKind::Separator) {
            item.drawX = drawX;
            item.drawY = baselineYDip - config.iconSize;
        } else {
            float slotFactor = (item.enterProgress >= 1.0f) ? 1.0f : EaseOutCubic(item.enterProgress);
            float riseOffset = (1.0f - slotFactor) * 8.0f;
            // Center the popping icon inside its expanding slot for rock-solid visual balance
            item.drawX = drawX + (slotWidths[i] - item.drawSize) * 0.5f;
            item.drawY = baselineYDip - item.drawSize - item.bounceOffset + riseOffset;
        }
        drawX += slotWidths[i] + slotSpacings[i];
    }

    return anyAnimating;
}

int AnimationEngine::HitTest(const std::vector<DockItem>& items, float xDip, float yDip) {
    for (size_t i = 0; i < items.size(); ++i) {
        const auto& item = items[i];
        if (item.kind == DockItemKind::Separator || item.isExiting) continue;
        float pad = 5.0f;
        float left = item.drawX - pad;
        float right = item.drawX + item.drawSize + pad;
        float top = item.drawY - pad;
        float bottom = item.drawY + item.drawSize + 14.0f; // Include reflection/indicator zone slightly
        if (xDip >= left && xDip <= right && yDip >= top && yDip <= bottom) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

} // namespace litedock
