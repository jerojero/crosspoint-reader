#pragma once
#include <EpdFontFamily.h>

#include <string>
#include <vector>

#include "DictionaryOrchestratedActivity.h"
#include "util/WordSelectNavigator.h"

class DictionaryDefinitionActivity final : public DictionaryOrchestratedActivity {
 public:
  explicit DictionaryDefinitionActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                        DictionaryLookupOrchestrator& orchestrator)
      : DictionaryOrchestratedActivity("DictionaryDefinition", renderer, mappedInput, orchestrator) {}

  void onEnter() override;

 private:
  // A single styled run within a display line.
  struct LayoutSegment {
    std::string text;
    EpdFontFamily::Style style = EpdFontFamily::REGULAR;
    bool isIpa = false;
  };

  // One wrapped display line, containing one or more styled segments.
  struct LayoutLine {
    std::vector<LayoutSegment> segments;
    uint8_t indentLevel = 0;
    bool isListItem = false;
  };

  std::vector<LayoutLine> layoutLines;
  int currentPage = 0;
  int linesPerPage = 0;
  int totalPages = 0;

  // Orientation-aware layout gutters
  int leftPadding = 20;
  int rightPadding = 20;
  int hintGutterHeight = 0;
  int contentX = 0;
  int hintGutterWidth = 0;
  int bodyStartY = 0;

  // Word-select mode
  bool isWordSelectMode = false;
  WordSelectNavigator navigator;

  // --- DictionaryOrchestratedActivity hooks ---
  void onLoop() override;
  void onRender() override;
  DispatchConfig getDispatchConfig() const override {
    return {.launchDefinition = false, .resetNavigatorOnCancel = true};
  }
  WordSelectNavigator* getNavigator() override { return &navigator; }
  void onDispatchCancelled() override { isWordSelectMode = false; }
  void onDefinitionUpdated() override;

  void wrapText();
  void wrapHtml();
  void wrapPlain();
  void extractWordsFromLayout();
};
