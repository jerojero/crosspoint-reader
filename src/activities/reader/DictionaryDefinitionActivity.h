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

  // Forward-declared; defined in .cpp. Holds state for HTML streaming wrap.
  struct HtmlWrapCtx;

  // Current page layout (one page only — rebuilt on each page turn)
  std::vector<LayoutLine> layoutLines;
  int currentPage = 0;
  int linesPerPage = 0;
  int totalPages = 0;
  int totalLineCount = 0;

  // Content type cached from .ifo ('h'=html, anything else=plain text).
  // Set once per definition in scanDefinition(); avoids re-reading .ifo on page turns.
  char contentType = 'm';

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

  // Streaming scan: counts total wrapped lines, computes totalPages,
  // and builds layoutLines for page 0 in a single pass.
  void scanDefinition();
  // Rebuild layoutLines for the given page (one page only).
  void buildPageLayout(int page);
  void extractWordsFromLayout();
};
