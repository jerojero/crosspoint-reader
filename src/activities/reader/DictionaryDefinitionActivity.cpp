#include "DictionaryDefinitionActivity.h"

#include <DictHtmlRenderer.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Utf8.h>

#include <memory>
#include <numeric>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "ReaderUtils.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/Dictionary.h"
#include "util/IpaUtils.h"

static constexpr char kBullet[] = "- ";

// ---------------------------------------------------------------------------
// HtmlWrapCtx — streaming HTML line-wrapping state (nested type, defined here)
// ---------------------------------------------------------------------------

struct DictionaryDefinitionActivity::HtmlWrapCtx {
  GfxRenderer& renderer;
  int maxWidth;
  int indentStep;
  int bulletWidth;

  // Wrapping cursor
  int currentX = 0;
  LayoutLine currentLine;
  int lineCount = 0;
  bool lineHasContent = false;  // true once any text is appended to currentLine
  std::vector<IpaTextSpan> ipaRuns;

  // Output gating: when output is non-null, lines in [targetStart, targetEnd) are stored.
  std::vector<LayoutLine>* output = nullptr;
  int targetStart = 0;
  int targetEnd = 0;

  void flushLine() {
    if (!lineHasContent) return;
    if (output && lineCount >= targetStart && lineCount < targetEnd) {
      output->push_back(std::move(currentLine));
    }
    currentLine = LayoutLine{};
    currentX = 0;
    lineHasContent = false;
    lineCount++;
  }

  void startLine(uint8_t indent, bool listItem) {
    currentLine.indentLevel = indent;
    currentLine.isListItem = listItem;
    currentX = indent * indentStep + (listItem ? bulletWidth : 0);
  }

  void appendToLine(const std::string& text, EpdFontFamily::Style style, bool isIpa, int width) {
    lineHasContent = true;
    if (output && lineCount >= targetStart && lineCount < targetEnd) {
      if (!currentLine.segments.empty() && currentLine.segments.back().style == style &&
          currentLine.segments.back().isIpa == isIpa) {
        currentLine.segments.back().text += text;
      } else {
        currentLine.segments.push_back({text, style, isIpa});
      }
    }
    currentX += width;
  }

  int getMixedWidth(const char* text, EpdFontFamily::Style style) {
    ipaRuns.clear();
    splitIpaRuns(text, ipaRuns);
    return std::accumulate(ipaRuns.begin(), ipaRuns.end(), 0, [&](int sum, const IpaTextSpan& run) {
      return sum +
             renderer.getTextWidth(run.isIpa ? IPA_FONT_ID : SETTINGS.getDefinitionFontId(), run.text.c_str(), style);
    });
  }

  void appendMixed(const char* text, EpdFontFamily::Style style) {
    ipaRuns.clear();
    splitIpaRuns(text, ipaRuns);
    for (const auto& run : ipaRuns) {
      const int fontId = run.isIpa ? IPA_FONT_ID : SETTINGS.getDefinitionFontId();
      appendToLine(run.text, style, run.isIpa, renderer.getTextWidth(fontId, run.text.c_str(), style));
    }
  }

  void breakToken(const std::string& tok, EpdFontFamily::Style style, uint8_t indentLevel) {
    const auto* bp = reinterpret_cast<const uint8_t*>(tok.c_str());
    std::string pending;
    int pendingWidth = 0;
    uint32_t cp;
    while ((cp = utf8NextCodepoint(&bp))) {
      char buf[5] = {};
      if (cp < 0x80) {
        buf[0] = static_cast<char>(cp);
      } else if (cp < 0x800) {
        buf[0] = static_cast<char>(0xC0 | (cp >> 6));
        buf[1] = static_cast<char>(0x80 | (cp & 0x3F));
      } else if (cp < 0x10000) {
        buf[0] = static_cast<char>(0xE0 | (cp >> 12));
        buf[1] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        buf[2] = static_cast<char>(0x80 | (cp & 0x3F));
      } else {
        buf[0] = static_cast<char>(0xF0 | (cp >> 18));
        buf[1] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        buf[2] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        buf[3] = static_cast<char>(0x80 | (cp & 0x3F));
      }
      const int cpLen = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
      std::string cpStr(buf, cpLen);
      const int fontId = isIpaCodepoint(cp) ? IPA_FONT_ID : SETTINGS.getDefinitionFontId();
      const int cpWidth = renderer.getTextWidth(fontId, cpStr.c_str(), style);
      if (!pending.empty() && currentX + pendingWidth + cpWidth > maxWidth) {
        appendMixed(pending.c_str(), style);
        flushLine();
        startLine(indentLevel, false);
        pending.clear();
        pendingWidth = 0;
      }
      pending += cpStr;
      pendingWidth += cpWidth;
    }
    if (!pending.empty()) appendMixed(pending.c_str(), style);
  }

  void processSpan(const char* text, int textLen, bool bold, bool italic, bool underline, uint8_t indentLevel,
                   bool newlineBefore, bool isListItem) {
    if (textLen <= 0 || !text || !text[0]) return;

    EpdFontFamily::Style style;
    if (bold && italic) {
      style = EpdFontFamily::BOLD_ITALIC;
    } else if (bold) {
      style = EpdFontFamily::BOLD;
    } else if (italic) {
      style = EpdFontFamily::ITALIC;
    } else {
      style = EpdFontFamily::REGULAR;
    }
    if (underline) style = static_cast<EpdFontFamily::Style>(style | EpdFontFamily::UNDERLINE);

    if (newlineBefore) {
      flushLine();
      startLine(indentLevel, isListItem);
    }

    // text is null-terminated (comes from pendingText.c_str() in streaming mode)
    const int spanWidth = getMixedWidth(text, style);
    if (currentX + spanWidth <= maxWidth) {
      appendMixed(text, style);
    } else {
      const char* p = text;
      while (*p) {
        bool hadSpace = false;
        while (*p == ' ') {
          hadSpace = true;
          ++p;
        }
        if (!*p) break;

        const char* tokStart = p;
        while (*p && *p != ' ') ++p;
        std::string tok(tokStart, p - tokStart);

        bool lineIsEmpty = !lineHasContent;
        std::string candidate = (!lineIsEmpty && hadSpace) ? " " + tok : tok;
        int candidateWidth = getMixedWidth(candidate.c_str(), style);

        if (currentX + candidateWidth > maxWidth && !lineIsEmpty) {
          flushLine();
          startLine(indentLevel, false);
          candidate = tok;
          candidateWidth = getMixedWidth(tok.c_str(), style);
        }

        if (currentX + candidateWidth > maxWidth) {
          breakToken(candidate, style, indentLevel);
        } else {
          appendMixed(candidate.c_str(), style);
        }
      }
    }
  }

  static void visitorCallback(void* ctx, const char* text, int textLen, bool bold, bool italic, bool underline,
                              uint8_t indentLevel, bool newlineBefore, bool isListItem) {
    static_cast<HtmlWrapCtx*>(ctx)->processSpan(text, textLen, bold, italic, underline, indentLevel, newlineBefore,
                                                isListItem);
  }
};

// ---------------------------------------------------------------------------
// Activity lifecycle
// ---------------------------------------------------------------------------

void DictionaryDefinitionActivity::onEnter() {
  Activity::onEnter();
  scanDefinition();
  requestUpdate();
}

void DictionaryDefinitionActivity::onDefinitionUpdated() {
  scanDefinition();
  currentPage = 0;
  isWordSelectMode = false;
}

// ---------------------------------------------------------------------------
// scanDefinition — single streaming pass: counts lines + builds page 0
// ---------------------------------------------------------------------------

void DictionaryDefinitionActivity::scanDefinition() {
  layoutLines.clear();
  layoutLines.shrink_to_fit();
  isWordSelectMode = false;
  navigator.reset();

  const auto& loc = orchestrator.getFoundLocation();

  // Compute orientation-aware layout parameters
  const auto orient = renderer.getOrientation();
  const auto metrics = UITheme::getInstance().getMetrics();
  const bool isLandscapeCw = orient == GfxRenderer::Orientation::LandscapeClockwise;
  const bool isLandscapeCcw = orient == GfxRenderer::Orientation::LandscapeCounterClockwise;
  const bool isInverted = orient == GfxRenderer::Orientation::PortraitInverted;
  hintGutterWidth = (isLandscapeCw || isLandscapeCcw) ? metrics.sideButtonHintsWidth : 0;
  hintGutterHeight = isInverted ? (metrics.buttonHintsHeight + metrics.verticalSpacing) : 0;
  contentX = isLandscapeCw ? hintGutterWidth : 0;
  const int sidePadding = metrics.contentSidePadding + SETTINGS.screenMargin;
  leftPadding = contentX + sidePadding;
  rightPadding = (isLandscapeCcw ? hintGutterWidth : 0) + sidePadding;
  bodyStartY = hintGutterHeight + metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing;

  const int lineHeight = static_cast<int>(renderer.getLineHeight(SETTINGS.getDefinitionFontId()) *
                                          SETTINGS.getDefinitionLineCompression());
  const int topArea = hintGutterHeight + metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing;
  const int bottomArea = metrics.buttonHintsHeight + metrics.verticalSpacing;

  linesPerPage = (renderer.getScreenHeight() - topArea - bottomArea) / lineHeight;
  if (linesPerPage < 1) linesPerPage = 1;

  // Use content type cached in DictLocation (populated by Dictionary::locate)
  contentType = loc.sametypesequence;

  if (contentType == 'h') {
    // HTML: streaming pass with visitor — counts lines and builds page 0
    const int screenWidth = renderer.getScreenWidth();
    const int maxWidth = screenWidth - leftPadding - rightPadding;
    const int indentStep = renderer.getTextWidth(SETTINGS.getDefinitionFontId(), "   ");
    const int bulletWidth = renderer.getTextWidth(SETTINGS.getDefinitionFontId(), kBullet);

    layoutLines.reserve(static_cast<size_t>(linesPerPage));
    HtmlWrapCtx ctx{renderer, maxWidth, indentStep, bulletWidth};
    ctx.output = &layoutLines;
    ctx.targetStart = 0;
    ctx.targetEnd = linesPerPage;
    ctx.startLine(0, false);

    const std::string dictPath = loc.folderPath + ".dict";
    DictHtmlRenderer htmlRenderer;
    SpanVisitor visitor;
    visitor.ctx = &ctx;
    visitor.onSpan = HtmlWrapCtx::visitorCallback;
    htmlRenderer.renderFromFileStreaming(dictPath.c_str(), loc.offset, loc.size, visitor);

    ctx.flushLine();
    totalLineCount = ctx.lineCount;
  } else {
    // Plain text: chunked file read — counts lines, builds page 0, records page offsets
    std::vector<IpaTextSpan> ipaRuns;
    const int screenWidth = renderer.getScreenWidth();
    const int maxWidth = screenWidth - leftPadding - rightPadding;
    const int spaceWidth = renderer.getSpaceWidth(SETTINGS.getDefinitionFontId(), EpdFontFamily::REGULAR);

    std::string currentWord;
    std::string currentLineText;
    int currentLineWidth = 0;
    int lineCount = 0;
    layoutLines.reserve(static_cast<size_t>(linesPerPage));

    // True when lineCount is in [0, linesPerPage) — i.e. page 0
    auto inPage = [&]() { return lineCount >= 0 && lineCount < linesPerPage; };

    auto emitLine = [&]() {
      if (currentLineText.empty()) return;
      if (inPage()) {
        LayoutLine line;
        ipaRuns.clear();
        splitIpaRuns(currentLineText.c_str(), ipaRuns);
        for (const auto& run : ipaRuns) {
          line.segments.push_back({run.text, EpdFontFamily::REGULAR, run.isIpa});
        }
        layoutLines.push_back(std::move(line));
      }
      currentLineText.clear();
      currentLineWidth = 0;
      lineCount++;
      if (lineCount % linesPerPage == 0) {
        // Record page boundary (will be adjusted to byte offset below)
      }
    };

    auto getMixedWidthPlain = [&](const std::string& text) -> int {
      ipaRuns.clear();
      splitIpaRuns(text.c_str(), ipaRuns);
      return std::accumulate(ipaRuns.begin(), ipaRuns.end(), 0, [&](int sum, const IpaTextSpan& run) {
        return sum + renderer.getTextWidth(run.isIpa ? IPA_FONT_ID : SETTINGS.getDefinitionFontId(), run.text.c_str());
      });
    };

    auto tryAppendWord = [&]() {
      if (currentWord.empty()) return;
      const int wordWidth = getMixedWidthPlain(currentWord);
      if (currentLineText.empty()) {
        currentLineText = currentWord;
        currentLineWidth = wordWidth;
      } else {
        const int testWidth = currentLineWidth + spaceWidth + wordWidth;
        if (testWidth <= maxWidth) {
          currentLineText += ' ';
          currentLineText += currentWord;
          currentLineWidth = testWidth;
        } else {
          emitLine();
          currentLineText = currentWord;
          currentLineWidth = wordWidth;
        }
      }
      currentWord.clear();
    };

    const std::string dictPath = loc.folderPath + ".dict";
    FsFile dictFile;
    if (!Storage.openFileForRead("DICT", dictPath.c_str(), dictFile)) {
      totalLineCount = 0;
      totalPages = 1;
      return;
    }
    dictFile.seekSet(loc.offset);

    uint32_t remaining = loc.size;
    char chunk[512];

    while (remaining > 0) {
      uint32_t toRead = remaining < sizeof(chunk) ? remaining : static_cast<uint32_t>(sizeof(chunk));
      int n = dictFile.read(reinterpret_cast<uint8_t*>(chunk), static_cast<int>(toRead));
      if (n <= 0) break;
      remaining -= static_cast<uint32_t>(n);

      for (int ci = 0; ci < n; ci++) {
        char c = chunk[ci];
        if (c == '\n') {
          tryAppendWord();
          emitLine();
        } else if (c == ' ') {
          tryAppendWord();
        } else {
          currentWord += c;
        }
      }
    }

    tryAppendWord();
    emitLine();
    dictFile.close();

    totalLineCount = lineCount;
  }

  totalPages = (totalLineCount + linesPerPage - 1) / linesPerPage;
  if (totalPages < 1) totalPages = 1;
}

// ---------------------------------------------------------------------------
// buildPageLayout — rebuild layoutLines for a single page
// ---------------------------------------------------------------------------

void DictionaryDefinitionActivity::buildPageLayout(int page) {
  layoutLines.clear();
  layoutLines.shrink_to_fit();

  const auto& loc = orchestrator.getFoundLocation();
  const int targetStart = page * linesPerPage;
  const int targetEnd = targetStart + linesPerPage;

  if (contentType == 'h') {
    // HTML: re-stream entire definition, only build lines in target range
    const int screenWidth = renderer.getScreenWidth();
    const int maxWidth = screenWidth - leftPadding - rightPadding;
    const int indentStep = renderer.getTextWidth(SETTINGS.getDefinitionFontId(), "   ");
    const int bulletWidth = renderer.getTextWidth(SETTINGS.getDefinitionFontId(), kBullet);

    layoutLines.reserve(static_cast<size_t>(linesPerPage));
    HtmlWrapCtx ctx{renderer, maxWidth, indentStep, bulletWidth};
    ctx.output = &layoutLines;
    ctx.targetStart = targetStart;
    ctx.targetEnd = targetEnd;
    ctx.startLine(0, false);

    const std::string dictPath = loc.folderPath + ".dict";
    DictHtmlRenderer htmlRenderer;
    SpanVisitor visitor;
    visitor.ctx = &ctx;
    visitor.onSpan = HtmlWrapCtx::visitorCallback;
    htmlRenderer.renderFromFileStreaming(dictPath.c_str(), loc.offset, loc.size, visitor);
    ctx.flushLine();
  } else {
    // Plain text: re-stream from beginning, only build lines in target range
    std::vector<IpaTextSpan> ipaRuns;
    const int screenWidth = renderer.getScreenWidth();
    const int maxWidth = screenWidth - leftPadding - rightPadding;
    const int spaceWidth = renderer.getSpaceWidth(SETTINGS.getDefinitionFontId(), EpdFontFamily::REGULAR);

    std::string currentWord;
    std::string currentLineText;
    int currentLineWidth = 0;
    int lineCount = 0;
    layoutLines.reserve(static_cast<size_t>(linesPerPage));

    auto inTarget = [&]() { return lineCount >= targetStart && lineCount < targetEnd; };

    auto emitLine = [&]() {
      if (currentLineText.empty()) return;
      if (inTarget()) {
        LayoutLine line;
        ipaRuns.clear();
        splitIpaRuns(currentLineText.c_str(), ipaRuns);
        for (const auto& run : ipaRuns) {
          line.segments.push_back({run.text, EpdFontFamily::REGULAR, run.isIpa});
        }
        layoutLines.push_back(std::move(line));
      }
      currentLineText.clear();
      currentLineWidth = 0;
      lineCount++;
    };

    auto getMixedWidthPlain = [&](const std::string& text) -> int {
      ipaRuns.clear();
      splitIpaRuns(text.c_str(), ipaRuns);
      return std::accumulate(ipaRuns.begin(), ipaRuns.end(), 0, [&](int sum, const IpaTextSpan& run) {
        return sum + renderer.getTextWidth(run.isIpa ? IPA_FONT_ID : SETTINGS.getDefinitionFontId(), run.text.c_str());
      });
    };

    auto tryAppendWord = [&]() {
      if (currentWord.empty()) return;
      const int wordWidth = getMixedWidthPlain(currentWord);
      if (currentLineText.empty()) {
        currentLineText = currentWord;
        currentLineWidth = wordWidth;
      } else {
        const int testWidth = currentLineWidth + spaceWidth + wordWidth;
        if (testWidth <= maxWidth) {
          currentLineText += ' ';
          currentLineText += currentWord;
          currentLineWidth = testWidth;
        } else {
          emitLine();
          currentLineText = currentWord;
          currentLineWidth = wordWidth;
        }
      }
      currentWord.clear();
    };

    const std::string dictPath = loc.folderPath + ".dict";
    FsFile dictFile;
    if (!Storage.openFileForRead("DICT", dictPath.c_str(), dictFile)) return;
    dictFile.seekSet(loc.offset);

    uint32_t remaining = loc.size;
    char chunk[512];

    while (remaining > 0) {
      // Early exit once we've built the target page
      if (lineCount >= targetEnd) break;

      uint32_t toRead = remaining < sizeof(chunk) ? remaining : static_cast<uint32_t>(sizeof(chunk));
      int n = dictFile.read(reinterpret_cast<uint8_t*>(chunk), static_cast<int>(toRead));
      if (n <= 0) break;
      remaining -= static_cast<uint32_t>(n);

      for (int ci = 0; ci < n; ci++) {
        char c = chunk[ci];
        if (c == '\n') {
          tryAppendWord();
          emitLine();
        } else if (c == ' ') {
          tryAppendWord();
        } else {
          currentWord += c;
        }
      }
    }

    tryAppendWord();
    emitLine();
    dictFile.close();
  }
}

// ---------------------------------------------------------------------------
// Word-select: extract words from the currently visible page
// ---------------------------------------------------------------------------

void DictionaryDefinitionActivity::extractWordsFromLayout() {
  const int lineHeight = static_cast<int>(renderer.getLineHeight(SETTINGS.getDefinitionFontId()) *
                                          SETTINGS.getDefinitionLineCompression());
  const int indentStep = renderer.getTextWidth(SETTINGS.getDefinitionFontId(), "   ");

  std::vector<WordSelectNavigator::WordInfo> words;
  words.reserve(64);
  std::vector<WordSelectNavigator::Row> rows;
  rows.reserve(16);
  std::string textPool;
  textPool.reserve(512);

  // layoutLines now holds exactly one page (indices 0..N)
  for (int i = 0; i < static_cast<int>(layoutLines.size()); i++) {
    const LayoutLine& line = layoutLines[i];
    const int16_t lineY = static_cast<int16_t>(bodyStartY + i * lineHeight);
    int x = leftPadding + line.indentLevel * indentStep;

    if (line.isListItem) {
      x += renderer.getTextWidth(SETTINGS.getDefinitionFontId(), kBullet);
    }

    for (const auto& seg : line.segments) {
      const int segFontId = seg.isIpa ? IPA_FONT_ID : SETTINGS.getDefinitionFontId();
      const int segSpaceWidth = renderer.getSpaceWidth(segFontId, seg.style);
      const char* p = seg.text.c_str();
      while (*p) {
        while (*p == ' ') {
          x += segSpaceWidth;
          ++p;
        }
        if (!*p) break;

        const char* tokStart = p;
        while (*p && *p != ' ') ++p;
        const size_t tokLen = static_cast<size_t>(p - tokStart);
        std::string tok(tokStart, tokLen);

        const int tokVisualWidth = renderer.getTextWidth(segFontId, tok.c_str(), seg.style);
        const int tokAdvanceX = renderer.getTextAdvanceX(segFontId, tok.c_str(), seg.style);
        std::string cleaned = Dictionary::cleanWord(tok);
        if (!cleaned.empty()) {
          uint16_t tokOff = WordSelectNavigator::poolAppend(textPool, tok.c_str(), tok.size());
          uint16_t cleanedOff = WordSelectNavigator::poolAppend(textPool, cleaned.c_str(), cleaned.size());
          WordSelectNavigator::WordInfo wi;
          wi.textOffset = tokOff;
          wi.textLen = static_cast<uint16_t>(tok.size());
          wi.lookupOffset = cleanedOff;
          wi.lookupLen = static_cast<uint16_t>(cleaned.size());
          wi.screenX = static_cast<int16_t>(x);
          wi.screenY = lineY;
          wi.width = static_cast<int16_t>(tokVisualWidth);
          wi.style = seg.style;
          wi.isIpa = seg.isIpa;
          wi.fontId = segFontId;
          words.push_back(wi);
        }
        x += tokAdvanceX;
      }
    }
  }

  WordSelectNavigator::organizeIntoRows(words, rows);
  navigator.load(std::move(words), std::move(rows), std::move(textPool));
}

// ---------------------------------------------------------------------------
// Input loop (onLoop — dispatch already handled by base class)
// ---------------------------------------------------------------------------

void DictionaryDefinitionActivity::onLoop() {
  // --- Word-select mode ---
  if (isWordSelectMode) {
    if (navigator.handleNavigation(mappedInput, renderer)) {
      requestUpdate();
    }

    if (orchestrator.handleMultiSelect(navigator)) return;

    if (!navigator.isMultiSelecting()) {
      if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        const auto* sel = navigator.getSelected();
        if (!sel) return;
        orchestrator.lookupOrPopup(navigator.getLookup(*sel));
        return;
      }

      // Long press Back: exit-all (fire at threshold).
      if (mappedInput.isPressed(MappedInputManager::Button::Back) &&
          mappedInput.getHeldTime() >= Dictionary::LONG_PRESS_MS) {
        setResult(ActivityResult{});
        finish();
        return;
      }

      // Short press Back: exit word-select mode.
      if (mappedInput.wasReleased(MappedInputManager::Button::Back) &&
          mappedInput.getHeldTime() < Dictionary::LONG_PRESS_MS) {
        isWordSelectMode = false;
        navigator.reset();
        requestUpdate();
      }
    }
    return;
  }

  // --- View mode ---
  const bool prevPage = mappedInput.wasReleased(MappedInputManager::Button::PageBack) ||
                        mappedInput.wasReleased(MappedInputManager::Button::Left);
  const bool nextPage = mappedInput.wasReleased(MappedInputManager::Button::PageForward) ||
                        mappedInput.wasReleased(MappedInputManager::Button::Right);

  if (prevPage && currentPage > 0) {
    currentPage--;
    buildPageLayout(currentPage);
    requestUpdate();
  }

  if (nextPage && currentPage < totalPages - 1) {
    currentPage++;
    buildPageLayout(currentPage);
    requestUpdate();
  }

  // Confirm: enter word-select mode (showLookupButton always true — Q-showLookup)
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    extractWordsFromLayout();
    if (!navigator.isEmpty()) {
      isWordSelectMode = true;
      requestUpdate();
    }
    return;
  }

  // Long press Back: exit-all (fire at threshold).
  if (mappedInput.isPressed(MappedInputManager::Button::Back) &&
      mappedInput.getHeldTime() >= Dictionary::LONG_PRESS_MS) {
    setResult(ActivityResult{});
    finish();
    return;
  }

  // Short press Back: chain pop or exit.
  if (mappedInput.wasReleased(MappedInputManager::Button::Back) &&
      mappedInput.getHeldTime() < Dictionary::LONG_PRESS_MS) {
    if (orchestrator.canPopChain()) {
      orchestrator.popChain();
      return;
    }
    ActivityResult r;
    r.isCancelled = true;
    setResult(std::move(r));
    finish();
    return;
  }
}

// ---------------------------------------------------------------------------
// Render (onRender — clearScreen and orchestrator overlay handled by base)
// ---------------------------------------------------------------------------

void DictionaryDefinitionActivity::onRender() {
  const auto metrics = UITheme::getInstance().getMetrics();
  const int lineHeight = static_cast<int>(renderer.getLineHeight(SETTINGS.getDefinitionFontId()) *
                                          SETTINGS.getDefinitionLineCompression());
  const int indentStep = renderer.getTextWidth(SETTINGS.getDefinitionFontId(), "   ");

  // Header
  GUI.drawHeader(renderer,
                 Rect{contentX, hintGutterHeight + metrics.topPadding, renderer.getScreenWidth() - hintGutterWidth,
                      metrics.headerHeight},
                 orchestrator.getFoundWord().c_str());

  // Body: draw layout lines for the current page (BW pass)
  // layoutLines holds exactly one page — always start at index 0.
  auto renderBody = [&]() {
    for (int i = 0; i < static_cast<int>(layoutLines.size()); i++) {
      const LayoutLine& line = layoutLines[i];
      const int y = bodyStartY + i * lineHeight;
      int x = leftPadding + line.indentLevel * indentStep;

      if (line.isListItem) {
        renderer.drawText(SETTINGS.getDefinitionFontId(), x, y, kBullet);
        x += renderer.getTextWidth(SETTINGS.getDefinitionFontId(), kBullet);
      }

      for (const auto& seg : line.segments) {
        const int segFontId = seg.isIpa ? IPA_FONT_ID : SETTINGS.getDefinitionFontId();
        renderer.drawText(segFontId, x, y, seg.text.c_str(), true, seg.style);
        if ((seg.style & EpdFontFamily::UNDERLINE) != 0) {
          const int segWidth = renderer.getTextWidth(segFontId, seg.text.c_str(), seg.style);
          const int underlineY = y + renderer.getFontAscenderSize(segFontId) + 2;
          renderer.drawLine(x, underlineY, x + segWidth, underlineY, true);
        }
        x += renderer.getTextAdvanceX(segFontId, seg.text.c_str(), seg.style);
      }
    }
  };
  renderBody();

  // Word-select mode: overlay highlighted word(s)
  if (isWordSelectMode) {
    navigator.renderHighlight(renderer, lineHeight);
    const auto labels = mappedInput.mapLabels("", "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    return;
  }

  // View mode: pagination indicator and button hints
  if (totalPages > 1) {
    char pageInfo[16];
    snprintf(pageInfo, sizeof(pageInfo), "%d/%d", currentPage + 1, totalPages);
    int textWidth = renderer.getTextWidth(SMALL_FONT_ID, pageInfo);
    renderer.drawText(SMALL_FONT_ID, renderer.getScreenWidth() - rightPadding - textWidth,
                      renderer.getScreenHeight() - metrics.buttonHintsHeight - metrics.verticalSpacing, pageInfo);
  }

  const char* btn3 = totalPages > 1 ? tr(STR_DIR_UP) : "";
  const char* btn4 = totalPages > 1 ? tr(STR_DIR_DOWN) : "";
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_LOOKUP_SHORT), btn3, btn4);
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);

  renderer.displayBuffer(HalDisplay::FAST_REFRESH);

  if (SETTINGS.textAntiAliasing) {
    ReaderUtils::renderAntiAliased(renderer, renderBody);
  }
}
