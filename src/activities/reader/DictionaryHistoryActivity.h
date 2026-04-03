#pragma once
#include <string>
#include <vector>

#include "DictionaryOrchestratedActivity.h"
#include "util/ButtonNavigator.h"
#include "util/LookupHistory.h"

class DictionaryHistoryActivity final : public DictionaryOrchestratedActivity {
 public:
  explicit DictionaryHistoryActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                     DictionaryLookupOrchestrator& orchestrator)
      : DictionaryOrchestratedActivity("DictionaryHistory", renderer, mappedInput, orchestrator) {}

  void onEnter() override;

 private:
  std::vector<LookupHistory::Entry> entries;
  int selectedIndex = 0;
  bool deleteConfirmMode = false;
  bool confirmReleaseConsumed = false;

  ButtonNavigator buttonNavigator;

  // Convert UI index (0 = most recent) to 0-based file index (0 = oldest).
  int fileIndexOf(int uiIndex) const { return static_cast<int>(entries.size()) - 1 - uiIndex; }

  static const char* glyphFor(LookupHistory::Status s);

  // --- DictionaryOrchestratedActivity hooks ---
  void onLoop() override;
  void onRender() override;
  DispatchConfig getDispatchConfig() const override { return {.reloadHistoryOnReturn = true}; }
  void onHistoryModified() override;
};
