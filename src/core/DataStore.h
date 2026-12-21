#pragma once

#include <string>
#include <vector>

namespace clara {

struct ClaraConfig {
  std::string aiMode = "offline";           // "offline" | "gemini"
  std::string geminiModel = "gemini-4-helium";
  bool localRagEnabled = true;
  bool autoContextualizer = false;
  bool audioTranscriber = true;
  bool cloudSyncEnabled = false;
  bool ecoEinkThrottle = true;
  float temperature = 0.3f;
  int contextWindow = 4096;
  std::string refreshProfile = "balanced";  // "balanced" | "fast" | "quality"
  int readerFontSize = 38;                  // 30, 34, 38, 44, 50 px
  int uiFontScalePct = 120;                 // 100, 110, 120, 130, 145 %
  std::string uiFontFamily = "Noto Sans";
  std::string readerFontFamily = "Noto Serif";
  bool hideSampleBook = false;
  int sleepTimeoutMin = 10;                 // auto-sleep after this many idle minutes, 0 = never
  std::string timeZone;                     // id from ClockSettings, empty = the device's own zone
};

struct GraphCitation {
  std::string label;
  std::string kind;    // "book" | "note" | "transcript"
  std::string target;  // book id / note id
  int chapterIndex = 0;
};

struct GraphNode {
  std::string id;
  std::string title;
  float x = 0.0f;  // relative to graph center (-450..+450)
  float y = 0.0f;
  bool primary = false;
  std::vector<GraphCitation> citations;
};

struct GraphEdge {
  std::string fromId;
  std::string toId;
};

struct Flashcard {
  std::string id;
  std::string topic;
  std::string question;
  std::string answer;
  std::string context;
  int intervalMinutes = 10;
  int reps = 0;
  float ease = 2.5f;
  uint64_t nextDueEpoch = 0;
};

struct NoteItem {
  std::string id;
  std::string title;
  std::string updatedDate;
  std::string body;
  std::vector<std::string> wikiLinks;
};

struct TranscriptItem {
  std::string id;
  std::string title;
  std::string duration;
  std::string sourcePath;
  std::string body;
};

struct HistoryEntry {
  std::string timestamp;
  std::string kind;     // "Synthesis" | "Query" | "Capture" | "Flashcards"
  std::string title;
  std::string summary;
};

struct ChatMessage {
  bool fromUser = false;
  std::string text;
  std::string citation;
};

class DataStore {
 public:
  bool init(const std::string& dataDir, const std::string& booksDir, const std::string& vaultDir);

  ClaraConfig& config() { return config_; }
  const ClaraConfig& config() const { return config_; }
  void saveConfig();

  std::string loadGeminiApiKey() const;
  bool saveGeminiApiKey(const std::string& key);
  const std::vector<std::string>& availableGeminiModels() const;
  void cycleModelOrEngine();

  std::vector<GraphNode>& graphNodes() { return nodes_; }
  const std::vector<GraphNode>& graphNodes() const { return nodes_; }
  std::vector<GraphEdge>& graphEdges() { return edges_; }
  const std::vector<GraphEdge>& graphEdges() const { return edges_; }
  void addOrConnectNode(const std::string& title, const std::string& connectToTitle,
                        const GraphCitation& citation);
  bool deleteGraphNode(size_t idx);
  void saveGraph();

  std::vector<Flashcard>& flashcards() { return cards_; }
  const std::vector<Flashcard>& flashcards() const { return cards_; }
  void reviewFlashcard(size_t idx, int rating /*0=Again,1=Hard,2=Good,3=Easy*/);
  void addFlashcard(const std::string& topic, const std::string& question,
                    const std::string& answer, const std::string& context);
  bool deleteFlashcard(size_t idx);
  void saveFlashcards();
  std::string exportAnkiTsv();

  const std::vector<NoteItem>& notes() const { return notes_; }
  NoteItem* findNoteById(const std::string& id);
  NoteItem* findNoteByTitle(const std::string& title);
  std::string createOrUpdateNote(const std::string& idOrEmpty, const std::string& title,
                                 const std::string& body, bool appendIfTitleExists = false);
  bool deleteNote(const std::string& id);
  void reloadNotes();

  const std::vector<TranscriptItem>& transcripts() const { return transcripts_; }
  bool deleteTranscript(size_t idx);
  void reloadTranscripts();

  int clearGeneratedData();

  const std::vector<HistoryEntry>& history() const { return history_; }
  void addHistory(const std::string& kind, const std::string& title, const std::string& summary);

  std::vector<ChatMessage>& chatMessages() { return chat_; }
  const std::vector<ChatMessage>& chatMessages() const { return chat_; }

  int pendingSyncCount() const { return pendingSyncCount_; }
  int syncVault();

  std::string dataDir() const { return dataDir_; }
  std::string vaultDir() const { return vaultDir_; }

 private:
  std::string dataDir_;
  std::string booksDir_;
  std::string vaultDir_;
  ClaraConfig config_;
  std::vector<GraphNode> nodes_;
  std::vector<GraphEdge> edges_;
  std::vector<Flashcard> cards_;
  std::vector<NoteItem> notes_;
  std::vector<TranscriptItem> transcripts_;
  std::vector<HistoryEntry> history_;
  std::vector<ChatMessage> chat_;
  int pendingSyncCount_ = 2;

  void seedDefaultsIfMissing(bool firstRun);
  void loadConfig();
  void loadGraph(bool firstRun);
  void loadFlashcards(bool firstRun);
  void loadHistory(bool firstRun);
  void saveHistory();
  std::vector<std::string> extractWikiLinks(const std::string& body) const;
};

}  // namespace clara
