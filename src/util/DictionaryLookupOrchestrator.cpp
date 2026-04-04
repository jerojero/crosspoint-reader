#include "DictionaryLookupOrchestrator.h"

#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <I18n.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <memory>

#include "../activities/Activity.h"
#include "../activities/ActivityManager.h"
#include "../activities/reader/DictionaryDefinitionActivity.h"
#include "../activities/reader/DictionarySuggestionsActivity.h"
#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/Dictionary.h"

DictionaryLookupOrchestrator::DictionaryLookupOrchestrator(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                                           std::string cachePath)
    : renderer(renderer), mappedInput(mappedInput), cachePath(std::move(cachePath)) {}

DictionaryLookupOrchestrator::~DictionaryLookupOrchestrator() {
  if (taskHandle != nullptr) {
    vTaskDelete(taskHandle);
    taskHandle = nullptr;
  }
}

// ---------------------------------------------------------------------------
// Lookup lifecycle
// ---------------------------------------------------------------------------

void DictionaryLookupOrchestrator::startLookup(const std::string& word) {
  // Kill any running task before spawning a new one (C-7 hardening)
  if (taskHandle != nullptr && !lookupDone) {
    vTaskDelete(taskHandle);
    taskHandle = nullptr;
  }

  lookupWord = word;
  foundWord.clear();
  foundLocation = DictLocation{};
  lookupProgress = 0;
  lookupDone = false;
  lookupCancelled = false;
  lookupCancelRequested = false;
  state = LookupState::LookingUp;
  activityManager.requestUpdateAndWait();
  xTaskCreate(taskEntry, "DictLookup", 4096, this, 1, &taskHandle);
}

void DictionaryLookupOrchestrator::startLookupAsSuggestion(const std::string& word) {
  nextIsSuggestion = true;
  startLookup(word);
}

void DictionaryLookupOrchestrator::setNotFound() {
  state = LookupState::NotFound;
  activityManager.requestUpdate();
}

// ---------------------------------------------------------------------------
// Dispatch — called by DictionaryOrchestratedActivity::loop()
// ---------------------------------------------------------------------------

bool DictionaryLookupOrchestrator::dispatch(Activity& caller, const DispatchConfig& config,
                                            WordSelectNavigator* navigator) {
  lastEventWasCancelled = false;

  if (!isActive()) return false;

  currentCaller = &caller;
  LookupEvent event = handleInput();

  switch (event) {
    case LookupEvent::FoundDefinition: {
      // History recording (guarded by chainBackNavInProgress)
      if (!cachePath.empty() && !chainBackNavInProgress) {
        LookupHistory::addWord(cachePath, lookupWord, toHistStatus(foundStatus));
        historyModified = true;
      }
      chainBackNavInProgress = false;

      if (config.launchDefinition) {
        // Launch Definition activity — chain push handled by Definition's in-place path
        Activity* callerForCb = currentCaller;
        bool reloadHistory = config.reloadHistoryOnReturn;
        callerForCb->startActivityForResult(
            std::make_unique<DictionaryDefinitionActivity>(renderer, mappedInput, *this),
            [this, callerForCb, reloadHistory](const ActivityResult& result) {
              if (reloadHistory) historyModified = true;
              if (!result.isCancelled) {
                callerForCb->setResult(ActivityResult{});
                callerForCb->finish();
              } else {
                activityManager.requestUpdate();
              }
            });
      } else {
        // In-place update (Definition activity) — push current headword onto chain
        if (!foundWord.empty() && chainWords.size() < CHAIN_CAP) {
          chainWords.push_back(foundWord);
        } else if (!foundWord.empty()) {
          // FIFO eviction (F-J)
          chainWords.erase(chainWords.begin());
          chainWords.push_back(foundWord);
          // Timed toast notification
          GUI.drawPopup(renderer, tr(STR_DICT_CHAIN_LIMIT));
          renderer.displayBuffer(HalDisplay::FAST_REFRESH);
          vTaskDelay(1000 / portTICK_PERIOD_MS);
        }
        // Update orchestrator state for the new definition
        definitionChanged = true;
        activityManager.requestUpdate();
      }
      break;
    }

    case LookupEvent::NotFoundDismissedBack:
      if (!cachePath.empty()) historyModified = true;
      activityManager.requestUpdate();
      break;

    case LookupEvent::NotFoundDismissedDone:
      caller.setResult(ActivityResult{});
      caller.finish();
      break;

    case LookupEvent::Cancelled:
      if (config.resetNavigatorOnCancel && navigator) {
        navigator->reset();
      }
      lastEventWasCancelled = true;
      activityManager.requestUpdate();
      break;

    case LookupEvent::None:
      break;
  }

  currentCaller = nullptr;
  return true;
}

// ---------------------------------------------------------------------------
// Chain back-navigation
// ---------------------------------------------------------------------------

void DictionaryLookupOrchestrator::popChain() {
  if (chainWords.empty()) return;
  std::string prevWord = chainWords.back();
  chainWords.pop_back();
  chainBackNavInProgress = true;
  startLookup(prevWord);
}

// ---------------------------------------------------------------------------
// Activity lifecycle cleanup (F-E)
// ---------------------------------------------------------------------------

void DictionaryLookupOrchestrator::onActivityExiting() {
  foundWord.clear();
  foundWord.shrink_to_fit();
  foundLocation.folderPath.clear();
  foundLocation.folderPath.shrink_to_fit();
  lookupWord.clear();
  lookupWord.shrink_to_fit();
  altFormWord.clear();
  altFormWord.shrink_to_fit();
  chainWords.clear();
  chainWords.shrink_to_fit();
  chainBackNavInProgress = false;
}

// ---------------------------------------------------------------------------
// Input handling (internal — called by dispatch)
// ---------------------------------------------------------------------------

DictionaryLookupOrchestrator::LookupEvent DictionaryLookupOrchestrator::handleInput() {
  if (state == LookupState::LookingUp) {
    if (lookupDone) {
      state = LookupState::Idle;
      taskHandle = nullptr;

      if (lookupCancelled) {
        nextIsSuggestion = false;
        return LookupEvent::Cancelled;
      }

      if (foundLocation.found) {
        foundWord = lookupWord;
        foundStatus = nextIsSuggestion ? FoundStatus::Suggestion : FoundStatus::Direct;
        nextIsSuggestion = false;
        return LookupEvent::FoundDefinition;
      }

      // Try stem variants (locate only — no definition loaded into RAM)
      auto stems = Dictionary::getStemVariants(lookupWord);
      for (const auto& stem : stems) {
        auto loc = Dictionary::locate(stem, {}, cachePath.c_str());
        if (loc.found) {
          foundWord = stem;
          foundLocation = std::move(loc);
          foundStatus = nextIsSuggestion ? FoundStatus::Suggestion : FoundStatus::Stem;
          nextIsSuggestion = false;
          return LookupEvent::FoundDefinition;
        }
      }

      // Try alt forms
      if (Dictionary::hasAltForms(cachePath.c_str())) {
        altFormWord = lookupWord;
        state = LookupState::AltFormPrompt;
        return LookupEvent::None;
      }

      handleLookupFailed();
      return LookupEvent::None;
    }

    // Task still running — check for cancel
    if (!lookupCancelRequested && mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      lookupCancelRequested = true;
      activityManager.requestUpdate();
    }
    return LookupEvent::None;
  }

  if (state == LookupState::AltFormPrompt) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      state = LookupState::Idle;
      std::string canonical = Dictionary::resolveAltForm(altFormWord, cachePath.c_str());
      if (!canonical.empty()) {
        auto loc = Dictionary::locate(canonical, {}, cachePath.c_str());
        if (loc.found) {
          foundWord = canonical;
          foundLocation = std::move(loc);
          foundStatus = nextIsSuggestion ? FoundStatus::Suggestion : FoundStatus::AltForm;
          nextIsSuggestion = false;
          return LookupEvent::FoundDefinition;
        }
      }
      handleLookupFailed();
      return LookupEvent::None;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      state = LookupState::Idle;
      handleLookupFailed();
      return LookupEvent::None;
    }
    return LookupEvent::None;
  }

  if (state == LookupState::NotFound) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      state = LookupState::Idle;
      return LookupEvent::NotFoundDismissedDone;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      state = LookupState::Idle;
      return LookupEvent::NotFoundDismissedBack;
    }
    return LookupEvent::None;
  }

  return LookupEvent::None;
}

// ---------------------------------------------------------------------------
// Overlay rendering
// ---------------------------------------------------------------------------

bool DictionaryLookupOrchestrator::render() {
  const auto& metrics = UITheme::getInstance().getMetrics();

  if (state == LookupState::LookingUp) {
    Rect popupLayout = GUI.drawPopup(renderer, tr(STR_DICT_LOOKING_UP));
    if (lookupProgress > 0) {
      GUI.fillPopupProgress(renderer, popupLayout, lookupProgress);
    }
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    return true;
  }

  if (state == LookupState::AltFormPrompt) {
    const int pageWidth = renderer.getScreenWidth();
    GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight},
                   tr(STR_DICT_SEARCH_ALT_FORMS));
    const int y =
        metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing + renderer.getLineHeight(UI_10_FONT_ID);
    renderer.drawCenteredText(UI_10_FONT_ID, y, altFormWord.c_str());
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_CONFIRM), "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    return true;
  }

  if (state == LookupState::NotFound) {
    GUI.drawPopup(renderer, tr(STR_DICT_NOT_FOUND));
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_DONE), "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    return true;
  }

  return false;
}

// ---------------------------------------------------------------------------
// Word selection helpers
// ---------------------------------------------------------------------------

bool DictionaryLookupOrchestrator::handleMultiSelect(WordSelectNavigator& navigator) {
  std::string msPhrase;
  const auto msAction = navigator.handleMultiSelectInput(mappedInput, msPhrase);
  if (msAction == WordSelectNavigator::MultiSelectAction::None) return false;
  switch (msAction) {
    case WordSelectNavigator::MultiSelectAction::PhraseReady:
      lookupOrPopup(msPhrase);
      return true;
    case WordSelectNavigator::MultiSelectAction::ExitedMultiSelect:
    case WordSelectNavigator::MultiSelectAction::EnteredMultiSelect:
      activityManager.requestUpdate();
      return true;
    default:
      return true;
  }
}

void DictionaryLookupOrchestrator::lookupOrPopup(const std::string& rawWord) {
  std::string cleaned = Dictionary::cleanWord(rawWord);
  if (cleaned.empty()) {
    showNoWordPopup();
  } else {
    startLookup(cleaned);
  }
}

void DictionaryLookupOrchestrator::showNoWordPopup() {
  GUI.drawPopup(renderer, tr(STR_DICT_NO_WORD));
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
  vTaskDelay(1000 / portTICK_PERIOD_MS);
  activityManager.requestUpdate();
}

// ---------------------------------------------------------------------------
// Suggestions / failed lookup
// ---------------------------------------------------------------------------

void DictionaryLookupOrchestrator::handleLookupFailed() {
  auto similar = Dictionary::findSimilar(lookupWord, 6, cachePath.c_str());
  if (!similar.empty()) {
    currentCaller->startActivityForResult(
        std::make_unique<DictionarySuggestionsActivity>(renderer, mappedInput, std::move(similar)),
        [this](const ActivityResult& result) {
          if (result.isCancelled) {
            if (!cachePath.empty()) {
              LookupHistory::addWord(cachePath, lookupWord, LookupHistory::Status::NotFound);
              historyModified = true;
            }
            nextIsSuggestion = false;
            activityManager.requestUpdate();
            return;
          }
          const auto& wr = std::get<WordResult>(result.data);
          startLookupAsSuggestion(wr.word);
        });
    return;
  }
  if (!cachePath.empty()) {
    LookupHistory::addWord(cachePath, lookupWord, LookupHistory::Status::NotFound);
    historyModified = true;
  }
  nextIsSuggestion = false;
  setNotFound();
}

// ---------------------------------------------------------------------------
// FreeRTOS task
// ---------------------------------------------------------------------------

void DictionaryLookupOrchestrator::taskEntry(void* param) {
  DictionaryLookupOrchestrator* self = static_cast<DictionaryLookupOrchestrator*>(param);
  self->runLookup();
  self->taskHandle = nullptr;
  vTaskDelete(nullptr);
}

void DictionaryLookupOrchestrator::progressCallback(void* ctx, int percent) {
  auto* self = static_cast<DictionaryLookupOrchestrator*>(ctx);
  self->lookupProgress = percent;
  activityManager.requestUpdate(true);
}

bool DictionaryLookupOrchestrator::cancelCallback(void* ctx) {
  return static_cast<DictionaryLookupOrchestrator*>(ctx)->lookupCancelRequested;
}

void DictionaryLookupOrchestrator::runLookup() {
  DictLookupCallbacks cbs;
  cbs.ctx = this;
  cbs.onProgress = &DictionaryLookupOrchestrator::progressCallback;
  cbs.shouldCancel = &DictionaryLookupOrchestrator::cancelCallback;
  foundLocation = Dictionary::locate(lookupWord, cbs, cachePath.c_str());
  lookupCancelled = lookupCancelRequested;
  lookupDone = true;
  activityManager.requestUpdate(true);
}
