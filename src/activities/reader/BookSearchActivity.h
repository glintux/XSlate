#pragma once

#include <Epub.h>

#include <memory>
#include <string>
#include <vector>

#include "BookTextScanner.h"
#include "activities/UiListActivity.h"

// Streams every EPUB spine chapter through CrossInk's BookTextScanner and lists
// matching snippets. Selecting a match returns a ProgressChangeResult with the
// hit's spineIndex and chapterProgress so the reader jumps straight to it;
// cancelling leaves the reader on its original page.
class BookSearchActivity final : public UiListActivity {
 public:
  explicit BookSearchActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::shared_ptr<Epub> epub,
                              std::string query);

  void onEnter() override;
  void loop() override;
  void render(RenderLock&& lock) override;

 private:
  int listCount() const override { return static_cast<int>(results_.size()); }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  void onBackButton() override;
  const char* headerTitle() const override { return titleBuf_.c_str(); }
  void drawFooter() override;

  void rebuildRowItems();
  void scanNextChapter();

  std::shared_ptr<Epub> epub_;
  std::string query_;
  std::string titleBuf_;
  BookTextScanner::Results results_;
  std::vector<freeink::ui::ListItem> rowItems_;
  std::vector<std::string> rowLabels_;
  std::vector<std::string> rowValues_;
  int nextSpine_ = 0;
  int totalSpines_ = 0;
  bool scanning_ = true;
};
