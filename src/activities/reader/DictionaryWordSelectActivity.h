#pragma once
#include <Epub/Page.h>

#include <memory>
#include <string>
#include <vector>

#include "DictionaryOrchestratedActivity.h"
#include "util/WordSelectNavigator.h"

class DictionaryWordSelectActivity final : public DictionaryOrchestratedActivity {
 public:
  explicit DictionaryWordSelectActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                        DictionaryLookupOrchestrator& orchestrator, std::unique_ptr<Page> page,
                                        int marginLeft, int marginTop, const std::string& nextPageFirstWord = "")
      : DictionaryOrchestratedActivity("DictionaryWordSelect", renderer, mappedInput, orchestrator),
        page(std::move(page)),
        marginLeft(marginLeft),
        marginTop(marginTop),
        nextPageFirstWord(nextPageFirstWord) {}

  void onEnter() override;

 private:
  std::unique_ptr<Page> page;
  int marginLeft;
  int marginTop;
  std::string nextPageFirstWord;

  WordSelectNavigator navigator;

  // --- DictionaryOrchestratedActivity hooks ---
  void onLoop() override;
  void onRender() override;
  DispatchConfig getDispatchConfig() const override { return {}; }
  WordSelectNavigator* getNavigator() override { return &navigator; }

  void extractWords(std::vector<WordSelectNavigator::WordInfo>& words, std::vector<WordSelectNavigator::Row>& rows,
                    std::string& textPool);
  void mergeHyphenatedWords(std::vector<WordSelectNavigator::WordInfo>& words,
                            std::vector<WordSelectNavigator::Row>& rows, std::string& textPool);
};
