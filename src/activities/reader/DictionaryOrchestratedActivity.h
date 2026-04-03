#pragma once

#include <string>

#include "../Activity.h"
#include "util/DictionaryLookupOrchestrator.h"

// Intermediate base class for dictionary lookup activities. Uses the Template
// Method pattern to hook the orchestrator into the Activity lifecycle.
// loop(), render(), and skipLoopDelay() are final — subclasses cannot bypass
// orchestrator hooks. Adding a new dictionary activity only requires
// implementing the abstract methods; orchestrator integration is automatic.
class DictionaryOrchestratedActivity : public Activity {
 protected:
  DictionaryLookupOrchestrator& orchestrator;

  // Subclasses implement these instead of Activity virtuals.
  virtual void onLoop() = 0;
  virtual void onRender() = 0;
  virtual DispatchConfig getDispatchConfig() const = 0;
  virtual WordSelectNavigator* getNavigator() { return nullptr; }

  // Optional hooks called after dispatch handles specific events.
  virtual void onDispatchCancelled() {}
  virtual void onDefinitionUpdated() {}
  virtual void onHistoryModified() {}

 public:
  DictionaryOrchestratedActivity(std::string name, GfxRenderer& renderer, MappedInputManager& mappedInput,
                                 DictionaryLookupOrchestrator& orchestrator)
      : Activity(std::move(name), renderer, mappedInput), orchestrator(orchestrator) {}

  void loop() final {
    auto config = getDispatchConfig();
    bool handled = orchestrator.dispatch(*this, config, getNavigator());
    if (handled) {
      if (orchestrator.wasLastEventCancelled()) onDispatchCancelled();
      if (orchestrator.consumeDefinitionChanged()) onDefinitionUpdated();
      if (config.reloadHistoryOnReturn && orchestrator.consumeHistoryModified()) onHistoryModified();
      return;
    }
    onLoop();
  }

  void render(RenderLock&&) final {
    renderer.clearScreen();
    if (orchestrator.render()) return;
    onRender();
  }

  void onExit() override {
    orchestrator.onActivityExiting();
    Activity::onExit();
  }

  bool skipLoopDelay() final { return orchestrator.skipLoopDelay(); }
};
