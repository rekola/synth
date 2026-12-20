#pragma once

#include <cellui/RenderingBudget.h>

enum class ScopeMode { CONTINUOUS, HOVER, PAUSED };

// DAW-specific choices; the shared budget owns the generic display policy.
struct PerformanceProfile {
  cellui::RenderingBudget budget;
  ScopeMode scopes = ScopeMode::CONTINUOUS;
  bool cell_meters = false;
  bool page_scroll = false;
};

inline PerformanceProfile profileFor(cellui::RenderingBudget budget) {
  const auto scopes = !budget.hover ? ScopeMode::PAUSED :
                      budget.autonomous_fps < 60 ? ScopeMode::HOVER : ScopeMode::CONTINUOUS;
  return {budget, scopes, budget.reduced_motion, budget.autonomous_fps <= 5};
}

inline bool scopeRuns(ScopeMode mode, bool hovered) {
  return mode == ScopeMode::CONTINUOUS || (mode == ScopeMode::HOVER && hovered);
}

// Input and explicit redraws never wait for the autonomous interval.
inline bool frameDue(cellui::RenderingBudget::Duration elapsed, bool requested, bool wanted, const PerformanceProfile & profile,
                     cellui::RenderingBudget::Duration idle_gap) {
  return requested || profile.budget.autonomousFrameDue(elapsed, wanted ? cellui::RenderingBudget::Duration{} : idle_gap);
}
