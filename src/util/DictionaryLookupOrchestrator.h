#pragma once
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <string>
#include <vector>

#include "Dictionary.h"
#include "LookupHistory.h"
#include "WordSelectNavigator.h"

class Activity;
class GfxRenderer;
class MappedInputManager;

// Per-activity dispatch configuration. "Default on" principle: new callers get
// the full pipeline; flags only disable specific behaviours.
struct DispatchConfig {
  bool launchDefinition = true;         // true: launch Definition on FoundDefinition
                                        // false: update in-place (Definition reads from orchestrator)
  bool reloadHistoryOnReturn = false;   // true: history activity reloads entries after return
  bool resetNavigatorOnCancel = false;  // true: reset navigator on Cancelled (F-B)
};

// Shared orchestrator for dictionary lookup flow. Owns the background lookup
// task, stems/alt-form fallback chain, chain back-navigation, and all overlay
// rendering. One instance per reader session, owned by EpubReaderActivity,
// passed by reference to all dictionary child activities.
class DictionaryLookupOrchestrator {
 public:
  enum class LookupState { Idle, LookingUp, AltFormPrompt, NotFound };
  enum class LookupEvent { None, FoundDefinition, NotFoundDismissedBack, NotFoundDismissedDone, Cancelled };
  enum class FoundStatus { Direct, Stem, AltForm, Suggestion };

  static LookupHistory::Status toHistStatus(FoundStatus fs) {
    switch (fs) {
      case FoundStatus::Direct:
        return LookupHistory::Status::Direct;
      case FoundStatus::Stem:
        return LookupHistory::Status::Stem;
      case FoundStatus::AltForm:
        return LookupHistory::Status::AltForm;
      case FoundStatus::Suggestion:
        return LookupHistory::Status::Suggestion;
      default:
        return LookupHistory::Status::NotFound;
    }
  }

  DictionaryLookupOrchestrator(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string cachePath);
  ~DictionaryLookupOrchestrator();

  // --- Dispatch (called by DictionaryOrchestratedActivity::loop()) ---

  // Process orchestrator state for this tick. Returns true if the orchestrator
  // handled input (caller should return from loop). Returns false if idle.
  bool dispatch(Activity& caller, const DispatchConfig& config, WordSelectNavigator* navigator = nullptr);

  // Post-dispatch query: was the last handled event Cancelled?
  bool wasLastEventCancelled() const { return lastEventWasCancelled; }

  // Post-dispatch query: did the definition change (in-place update)?
  // Consuming: returns true once then clears.
  bool consumeDefinitionChanged() {
    bool v = definitionChanged;
    definitionChanged = false;
    return v;
  }

  // Post-dispatch query: was history modified?
  // Consuming: returns true once then clears.
  bool consumeHistoryModified() {
    bool v = historyModified;
    historyModified = false;
    return v;
  }

  // --- Overlay rendering ---

  bool render();
  bool skipLoopDelay() const { return state == LookupState::LookingUp; }

  // --- Lookup API (used by activities' onLoop) ---

  void startLookup(const std::string& word);
  void startLookupAsSuggestion(const std::string& word);
  void lookupOrPopup(const std::string& rawWord);
  void showNoWordPopup();
  bool handleMultiSelect(WordSelectNavigator& navigator);

  // --- Chain back-navigation (F-J: FIFO-capped at 8) ---

  bool canPopChain() const { return !chainWords.empty(); }
  void popChain();

  // --- Activity lifecycle ---

  // Called by DictionaryOrchestratedActivity::onExit(). Clears all strings
  // and chain state to free idle DRAM (F-E). Does NOT kill the task.
  void onActivityExiting();

  // --- Getters ---

  const std::string& getLookupWord() const { return lookupWord; }
  const std::string& getFoundWord() const { return foundWord; }
  const DictLocation& getFoundLocation() const { return foundLocation; }
  FoundStatus getFoundStatus() const { return foundStatus; }
  const std::string& getCachePath() const { return cachePath; }

 private:
  static constexpr int CHAIN_CAP = 8;

  GfxRenderer& renderer;
  MappedInputManager& mappedInput;
  std::string cachePath;

  // Lookup state
  LookupState state = LookupState::Idle;
  FoundStatus foundStatus = FoundStatus::Direct;
  bool nextIsSuggestion = false;

  std::string lookupWord;
  std::string foundWord;
  DictLocation foundLocation;
  std::string altFormWord;

  // Chain back-navigation (moved from DictionaryDefinitionActivity)
  std::vector<std::string> chainWords;
  bool chainBackNavInProgress = false;

  // Post-dispatch flags
  bool lastEventWasCancelled = false;
  bool definitionChanged = false;
  bool historyModified = false;

  // Stored during dispatch() for handleLookupFailed() (Q-6)
  Activity* currentCaller = nullptr;

  // FreeRTOS task
  volatile int lookupProgress = 0;
  volatile bool lookupDone = false;
  volatile bool lookupCancelled = false;
  volatile bool lookupCancelRequested = false;
  TaskHandle_t taskHandle = nullptr;

  bool isActive() const { return state != LookupState::Idle; }
  LookupEvent handleInput();
  void setNotFound();
  void runLookup();
  void handleLookupFailed();
  static void taskEntry(void* param);
  static void progressCallback(void* ctx, int percent);
  static bool cancelCallback(void* ctx);
};
