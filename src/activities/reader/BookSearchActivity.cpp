#include "BookSearchActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>

#include <cstdio>

#include "MappedInputManager.h"
#include "components/UITheme.h"

namespace fui = freeink::ui;

BookSearchActivity::BookSearchActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                       std::shared_ptr<Epub> epub, std::string query)
    : UiListActivity("BookSearch", renderer, mappedInput), epub_(std::move(epub)), query_(std::move(query)) {
  titleBuf_ = "Search: " + query_;
  totalSpines_ = epub_ ? epub_->getSpineItemsCount() : 0;
  scanning_ = (totalSpines_ > 0 && !query_.empty());
}

void BookSearchActivity::onEnter() {
  UiListActivity::onEnter();
  requestUpdate();
}

void BookSearchActivity::scanNextChapter() {
  if (!scanning_ || !epub_) return;
  if (nextSpine_ >= totalSpines_ || results_.size() >= BookTextScanner::MAX_HITS) {
    scanning_ = false;
    rebuildRowItems();
    requestUpdate();
    return;
  }

  const auto spine = epub_->getSpineItem(nextSpine_);
  if (!spine.href.empty()) {
    const int tocIdx = epub_->getTocIndexForSpineIndex(nextSpine_);
    const float bookPct =
        totalSpines_ > 0 ? (static_cast<float>(nextSpine_) * 100.0f / static_cast<float>(totalSpines_)) : 0.0f;
    BookTextScanner scanner(query_, static_cast<uint16_t>(nextSpine_), static_cast<int16_t>(tocIdx), bookPct, results_);
    if (scanner.ready()) {
      epub_->readItemContentsToStream(spine.href, scanner, 1024);
      scanner.finish();
    }
  }
  ++nextSpine_;
  if (nextSpine_ >= totalSpines_ || results_.size() >= BookTextScanner::MAX_HITS) {
    scanning_ = false;
  }
  rebuildRowItems();
  requestUpdate();
}

void BookSearchActivity::rebuildRowItems() {
  rowLabels_.clear();
  rowValues_.clear();
  rowItems_.clear();
  rowLabels_.reserve(results_.size());
  rowValues_.reserve(results_.size());
  rowItems_.reserve(results_.size());

  for (size_t i = 0; i < results_.size(); ++i) {
    const auto& hit = results_[i];
    rowLabels_.emplace_back(hit.snippet);
    char vbuf[24];
    std::snprintf(vbuf, sizeof(vbuf), "%u%%", static_cast<unsigned>(hit.bookPercent));
    rowValues_.emplace_back(vbuf);
    fui::ListItem item{};
    item.label = rowLabels_.back().c_str();
    item.value = rowValues_.back().c_str();
    item.actionValue = static_cast<int>(i);
    rowItems_.push_back(item);
  }
}

void BookSearchActivity::loop() {
  if (scanning_) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      scanning_ = false;
      onBackButton();
      return;
    }
    scanNextChapter();
    return;
  }
  UiListActivity::loop();
}

void BookSearchActivity::buildScreen(UiScreen& screen) {
  if (results_.empty()) return;
  fui::ListProps props{};
  props.items = rowItems_.data();
  props.itemCount = static_cast<int>(rowItems_.size());
  props.action = ACTION_ROW;
  syncListViewport(screen, props);
  screen.list(props);
}

void BookSearchActivity::render(RenderLock&& lock) {
  if (!results_.empty()) {
    UiListActivity::render(std::move(lock));
    return;
  }
  renderer.clearScreen();
  drawChrome();
  const int cy = renderer.getScreenHeight() / 2 - 20;
  char msg[64];
  if (scanning_) {
    std::snprintf(msg, sizeof(msg), "Searching %d / %d...", nextSpine_, totalSpines_);
  } else {
    std::snprintf(msg, sizeof(msg), "No matches found.");
  }
  renderer.drawCenteredText(UI_12_FONT_ID, cy, msg);
  drawFooter();
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void BookSearchActivity::activateIndex(const int index) {
  if (index < 0 || index >= static_cast<int>(results_.size())) return;
  app.clearTapFlash();
  const auto& hit = results_[index];
  ProgressChangeResult res{};
  res.spineIndex = hit.spineIndex;
  res.percentage = hit.chapterProgress;
  res.hasSavedProgress = false;
  setResult(std::move(res));
  finish();
}

void BookSearchActivity::onBackButton() {
  ActivityResult cancelled;
  cancelled.isCancelled = true;
  setResult(std::move(cancelled));
  finish();
}

void BookSearchActivity::drawFooter() {
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), results_.empty() ? "" : tr(STR_SELECT),
                                            tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}
