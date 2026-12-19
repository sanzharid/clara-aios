#pragma once

#include "core/BookLibrary.h"
#include "core/DataStore.h"
#include "platform/Platform.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace clara {

struct SynthesisResult {
  std::string coreConcept;
  std::string citationLabel;
  std::vector<std::string> relatedNotes;
  std::string relatedNoteId;
  std::string detailText;
  bool usedCloud = false;
};

class AiEngine {
 public:
  AiEngine(Platform& platform, DataStore& store, BookLibrary& library);
  ~AiEngine();

  SynthesisResult synthesizePassage(const BookEntry* book, int chapterIdx,
                                    const std::string& passage, bool deepen = false,
                                    bool allowCloud = true);

  std::string chatQuery(const std::string& query, const std::string& activePassage,
                        std::string& citationOut, bool& usedCloudOut);

  int generateFlashcardsFromPassage(const std::string& passage, const std::string& sourceRef);

  std::string lookupTerms(const std::string& passage);

  bool callGeminiRaw(const std::string& systemInstr,
                     const std::string& prompt,
                     std::string& replyOut,
                     std::string& errOut,
                     bool enableGoogleSearch = false,
                     int maxOutputTokens = 8192,
                     const std::string& thinkingLevel = "");

  // Async cloud request support (triggers callback-free pollable state)
  bool isBusy() const { return busy_.load(); }
  void startAsyncChat(const std::string& query, const std::string& activePassage);
  bool consumeAsyncChatResult(std::string& replyOut, std::string& citationOut, bool& usedCloudOut);

 private:
  Platform& platform_;
  DataStore& store_;
  BookLibrary& library_;

  std::atomic<bool> busy_{false};
  std::atomic<bool> resultReady_{false};
  std::mutex resultMutex_;
  std::thread worker_;
  std::string pendingReply_;
  std::string pendingCitation_;
  bool pendingUsedCloud_ = false;

  std::vector<std::string> tokenize(const std::string& s) const;
  int scoreOverlap(const std::vector<std::string>& qTokens, const std::string& docText) const;
  bool callGeminiText(const std::string& systemInstr, const std::string& prompt,
                      std::string& replyOut, std::string& errOut);
};

}  // namespace clara
