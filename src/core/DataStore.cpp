#include "core/DataStore.h"

#include <ArduinoJson.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace clara {

namespace {

std::string trimStr(std::string s) {
  while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) {
    s.pop_back();
  }
  size_t b = 0;
  while (b < s.size() && (s[b] == '\n' || s[b] == '\r' || s[b] == ' ' || s[b] == '\t')) {
    ++b;
  }
  return s.substr(b);
}

bool readFileText(const fs::path& p, std::string& out) {
  std::ifstream ifs(p, std::ios::binary);
  if (!ifs) return false;
  std::ostringstream oss;
  oss << ifs.rdbuf();
  out = oss.str();
  return true;
}

bool writeFileText(const fs::path& p, const std::string& content) {
  std::error_code ec;
  fs::create_directories(p.parent_path(), ec);
  std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
  if (!ofs) return false;
  ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
  return ofs.good();
}

std::string slugify(const std::string& s) {
  std::string out;
  bool lastDash = false;
  for (unsigned char ch : s) {
    if (std::isalnum(ch)) {
      out.push_back(static_cast<char>(std::tolower(ch)));
      lastDash = false;
    } else if (!lastDash && !out.empty()) {
      out.push_back('-');
      lastDash = true;
    }
  }
  while (!out.empty() && out.back() == '-') out.pop_back();
  return out.empty() ? "item" : out;
}

std::string currentDateLabel() {
  time_t t = std::time(nullptr);
  struct tm lt {};
#if defined(_WIN32)
  localtime_s(&lt, &t);
#else
  localtime_r(&t, &lt);
#endif
  char buf[32];
  std::strftime(buf, sizeof(buf), "%b %d", &lt);
  return std::string(buf);
}

std::string currentTimeLabel() {
  time_t t = std::time(nullptr);
  struct tm lt {};
#if defined(_WIN32)
  localtime_s(&lt, &t);
#else
  localtime_r(&t, &lt);
#endif
  char buf[32];
  std::strftime(buf, sizeof(buf), "%I:%M %p", &lt);
  if (buf[0] == '0') return std::string(buf + 1);
  return std::string(buf);
}

std::string toLowerAscii(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

}  // namespace

bool DataStore::init(const std::string& dataDir, const std::string& booksDir, const std::string& vaultDir) {
  dataDir_ = dataDir;
  booksDir_ = booksDir;
  vaultDir_ = vaultDir;

  std::error_code ec;
  fs::create_directories(fs::path(dataDir_) / "notes", ec);
  fs::create_directories(fs::path(dataDir_) / "transcripts", ec);
  fs::create_directories(fs::path(vaultDir_) / "notes", ec);
  fs::create_directories(fs::path(vaultDir_) / "transcripts", ec);

  bool firstRun = !fs::exists(fs::path(dataDir_) / ".initialized") &&
                  !fs::exists(fs::path(dataDir_) / "config.json");

  seedDefaultsIfMissing(firstRun);
  loadConfig();
  loadGraph(firstRun);
  loadFlashcards(firstRun);
  reloadNotes();
  reloadTranscripts();
  loadHistory(firstRun);

  if (!fs::exists(fs::path(dataDir_) / ".initialized")) {
    writeFileText(fs::path(dataDir_) / ".initialized", "1\n");
  }

  if (chat_.empty()) {
    chat_.push_back({false,
                     "Clara AIOS v4.1 Copilot ready. Ask about your current book, cross-reference your Knowledge "
                     "Graph, or capture insights into your Second Brain.",
                     "Local RAG Indexer • " + std::to_string(nodes_.size()) + " nodes"});
  }
  return true;
}

void DataStore::seedDefaultsIfMissing(bool firstRun) {
  fs::path notesDir = fs::path(dataDir_) / "notes";
  fs::path trDir = fs::path(dataDir_) / "transcripts";

  if (firstRun) {
    if (!fs::exists(notesDir / "the-machine-paradigm.md")) {
      writeFileText(notesDir / "the-machine-paradigm.md",
                    "# The Machine Paradigm\n\n"
                    "Modern [[Technology & Attention]] shifts cognition toward narrow, utilitarian focus—mirroring "
                    "the left hemisphere's appetite for certainty and control.\n\n"
                    "By contrast, [[Gestalt Perception]] preserves the living whole before breaking experience into parts. "
                    "Related: [[Cognitive Architecture]], [[The Master & His Emissary]].\n");
    }
    if (!fs::exists(notesDir / "cognitive-architecture.md")) {
      writeFileText(notesDir / "cognitive-architecture.md",
                    "# Cognitive Architecture\n\n"
                    "[[Neural Plasticity]] allows deliberate reading and [[Active Recall]] to reshape how new concepts "
                    "are integrated across hemispheres.\n\n"
                    "Page 204 synthesis: Right-hemisphere holistic intake precedes left-hemisphere categorization and "
                    "symbolic abstraction. Connected to [[Epistemology]] and [[Hemispheric Bias]].\n");
    }
    if (!fs::exists(notesDir / "right-hemisphere-synthesis.md")) {
      writeFileText(notesDir / "right-hemisphere-synthesis.md",
                    "# Right Hemisphere Synthesis\n\n"
                    "In Chapter 7 of [[The Master & His Emissary]], McGilchrist argues that [[Embodied Cognition]] "
                    "and broad, vigilant attention ground human understanding.\n\n"
                    "When [[Divided Attention]] fragments reading, E-Ink deep reading restores sustained presence.\n");
    }
    if (!fs::exists(notesDir / "reading-reflections.md")) {
      writeFileText(notesDir / "reading-reflections.md",
                    "# Reading Reflections\n\n"
                    "Slow, distraction-free reading on 300 PPI E-Ink pairs naturally with [[Active Recall]] flashcards "
                    "and structured [[Knowledge Graph]] backlinks.\n");
    }

    if (!fs::exists(trDir / "ep42-attention-eink.md")) {
      writeFileText(trDir / "ep42-attention-eink.md",
                    "# Ep. 42 — Attention, E-Ink & The Divided Brain\n"
                    "Duration: 38:14 • Speaker Transcript\n\n"
                    "[00:02:10] Host: Welcome back. Today we examine why reflective E-Ink interfaces protect deep attention "
                    "compared to backlit notification feeds.\n\n"
                    "[00:11:45] Guest: McGilchrist's thesis in The Master and His Emissary maps directly onto software design. "
                    "Broad, unhurried context lets the right hemisphere perceive wholes rather than isolated fragments.\n\n"
                    "[00:24:30] Host: When an AI assistant sits quietly in the margin—surfacing citations and active recall "
                    "only when invited—it augments [[Cognitive Architecture]] without hijacking focus.\n");
    }
  }

  fs::path cfgPath = fs::path(dataDir_) / "config.json";
  if (!fs::exists(cfgPath)) {
    config_ = ClaraConfig{};
    if (!loadGeminiApiKey().empty()) {
      config_.aiMode = "gemini";
      config_.cloudSyncEnabled = true;
    }
    saveConfig();
  }
}

void DataStore::loadConfig() {
  std::string raw;
  if (!readFileText(fs::path(dataDir_) / "config.json", raw)) {
    if (!loadGeminiApiKey().empty()) {
      config_.aiMode = "gemini";
      config_.cloudSyncEnabled = true;
    }
    return;
  }
  JsonDocument doc;
  if (deserializeJson(doc, raw) != DeserializationError::Ok) return;

  bool hasKey = !loadGeminiApiKey().empty();
  config_.aiMode = doc["aiMode"] | (hasKey ? "gemini" : "offline");
  config_.geminiModel = doc["geminiModel"] | "gemini-4-helium";
  config_.localRagEnabled = doc["localRagEnabled"] | true;
  config_.autoContextualizer = doc["autoContextualizer"] | false;
  config_.audioTranscriber = doc["audioTranscriber"] | true;
  config_.cloudSyncEnabled = doc["cloudSyncEnabled"] | hasKey;
  config_.ecoEinkThrottle = doc["ecoEinkThrottle"] | true;
  config_.temperature = doc["temperature"] | 0.3f;
  config_.contextWindow = doc["contextWindow"] | 4096;
  config_.refreshProfile = doc["refreshProfile"] | "balanced";
  config_.readerFontSize = std::clamp(doc["readerFontSize"] | 38, 22, 76);
  config_.readerLineSpacing = std::clamp(doc["readerLineSpacing"] | 130, 100, 180);
  config_.readerMargin = std::clamp(doc["readerMargin"] | 56, 24, 164);
  config_.readerJustify = doc["readerJustify"] | true;
  config_.readerDarkPage = doc["readerDarkPage"] | false;
  config_.uiFontScalePct = std::clamp(doc["uiFontScalePct"] | 120, 100, 145);
  config_.uiFontFamily = doc["uiFontFamily"] | "Noto Sans";
  config_.readerFontFamily = doc["readerFontFamily"] | "Noto Serif";
  config_.hideSampleBook = doc["hideSampleBook"] | false;
  config_.sleepTimeoutMin = std::clamp(doc["sleepTimeoutMin"] | 10, 0, 120);
  config_.timeZone = doc["timeZone"] | "";
  config_.dockSlots = defaultDockSlots();
  size_t slot = 0;
  for (JsonVariantConst v : doc["dockSlots"].as<JsonArrayConst>()) {
    if (slot >= kDockSlots) break;
    if (v.is<const char*>()) config_.dockSlots[slot] = v.as<const char*>();
    ++slot;
  }
}

void DataStore::saveConfig() {
  JsonDocument doc;
  doc["aiMode"] = config_.aiMode;
  doc["geminiModel"] = config_.geminiModel;
  doc["localRagEnabled"] = config_.localRagEnabled;
  doc["autoContextualizer"] = config_.autoContextualizer;
  doc["audioTranscriber"] = config_.audioTranscriber;
  doc["cloudSyncEnabled"] = config_.cloudSyncEnabled;
  doc["ecoEinkThrottle"] = config_.ecoEinkThrottle;
  doc["temperature"] = config_.temperature;
  doc["contextWindow"] = config_.contextWindow;
  doc["refreshProfile"] = config_.refreshProfile;
  doc["readerFontSize"] = config_.readerFontSize;
  doc["readerLineSpacing"] = config_.readerLineSpacing;
  doc["readerMargin"] = config_.readerMargin;
  doc["readerJustify"] = config_.readerJustify;
  doc["readerDarkPage"] = config_.readerDarkPage;
  doc["uiFontScalePct"] = config_.uiFontScalePct;
  doc["uiFontFamily"] = config_.uiFontFamily;
  doc["readerFontFamily"] = config_.readerFontFamily;
  doc["hideSampleBook"] = config_.hideSampleBook;
  doc["sleepTimeoutMin"] = config_.sleepTimeoutMin;
  doc["timeZone"] = config_.timeZone;
  JsonArray dock = doc["dockSlots"].to<JsonArray>();
  for (const auto& s : config_.dockSlots) dock.add(s);
  std::string out;
  serializeJsonPretty(doc, out);
  writeFileText(fs::path(dataDir_) / "config.json", out);
}

std::string DataStore::loadGeminiApiKey() const {
  std::string raw;
  if (readFileText(fs::path(dataDir_) / "gemini_api_key.txt", raw)) {
    std::string trimmed = trimStr(raw);
    if (!trimmed.empty()) return trimmed;
  }
  if (readFileText("/mnt/onboard/.crosspoint/gemini_api_key.txt", raw)) {
    std::string trimmed = trimStr(raw);
    if (!trimmed.empty()) return trimmed;
  }
  return {};
}

bool DataStore::saveGeminiApiKey(const std::string& key) {
  std::string trimmed = trimStr(key);
  bool ok = writeFileText(fs::path(dataDir_) / "gemini_api_key.txt", trimmed);
  if (ok && !trimmed.empty()) {
    config_.aiMode = "gemini";
    config_.cloudSyncEnabled = true;
    saveConfig();
  }
  return ok;
}

const std::vector<std::string>& DataStore::availableGeminiModels() const {
  static const std::vector<std::string> models = {
      "gemini-4-helium",
      "gemini-4-hydrogen",
      "gemini-4-neon",
      "gemini-4-carbon",
      "gemini-3.5-flash-lite",
      "gemini-2.5-flash",
  };
  return models;
}

void DataStore::cycleModelOrEngine() {
  if (config_.aiMode == "offline") {
    config_.aiMode = "gemini";
    config_.geminiModel = availableGeminiModels().front();
  } else {
    const auto& models = availableGeminiModels();
    auto it = std::find(models.begin(), models.end(), config_.geminiModel);
    if (it == models.end() || (it + 1) == models.end()) {
      config_.aiMode = "offline";
    } else {
      config_.geminiModel = *(it + 1);
    }
  }
  saveConfig();
}

void DataStore::loadGraph(bool firstRun) {
  nodes_.clear();
  edges_.clear();

  fs::path gp = fs::path(dataDir_) / "graph.json";
  std::string raw;
  if (readFileText(gp, raw)) {
    JsonDocument doc;
    if (deserializeJson(doc, raw) == DeserializationError::Ok && doc["nodes"].is<JsonArrayConst>()) {
      for (JsonObjectConst n : doc["nodes"].as<JsonArrayConst>()) {
        GraphNode node;
        node.id = n["id"] | "";
        node.title = n["title"] | "";
        node.x = n["x"] | 0.0f;
        node.y = n["y"] | 0.0f;
        node.primary = n["primary"] | false;
        if (n["citations"].is<JsonArrayConst>()) {
          for (JsonObjectConst c : n["citations"].as<JsonArrayConst>()) {
            GraphCitation cit;
            cit.label = c["label"] | "";
            cit.kind = c["kind"] | "note";
            cit.target = c["target"] | "";
            cit.chapterIndex = c["chapterIndex"] | 0;
            node.citations.push_back(std::move(cit));
          }
        }
        if (!node.id.empty()) nodes_.push_back(std::move(node));
      }
      if (doc["edges"].is<JsonArrayConst>()) {
        for (JsonObjectConst e : doc["edges"].as<JsonArrayConst>()) {
          GraphEdge edge;
          edge.fromId = e["from"] | "";
          edge.toId = e["to"] | "";
          if (!edge.fromId.empty() && !edge.toId.empty()) edges_.push_back(std::move(edge));
        }
      }
      return;
    }
  }
  if (!firstRun) return;

  // Pre-seed iconic Clara AIOS Second Brain graph matching specification Image 2 #02
  auto addCit = [](GraphNode& n, std::string lbl, std::string kind, std::string tgt, int ch = 0) {
    n.citations.push_back({std::move(lbl), std::move(kind), std::move(tgt), ch});
  };

  GraphNode n0{"gestalt-perception", "Gestalt Perception", 0.0f, 10.0f, true, {}};
  addCit(n0, "Ch. 7: Primacy of the Right Hemisphere", "book", "master-emissary", 1);
  addCit(n0, "Note: \"The Machine Paradigm\" (Oct 12)", "note", "the-machine-paradigm", 0);
  addCit(n0, "Note: \"Right Hemisphere Synthesis\"", "note", "right-hemisphere-synthesis", 0);
  addCit(n0, "Ch. 1: The Divided Brain", "book", "master-emissary", 0);
  addCit(n0, "Ep. 42 — Attention & E-Ink", "transcript", "ep42-attention-eink", 0);

  GraphNode n1{"master-emissary", "The Master & His Emissary", 80.0f, -240.0f, false, {}};
  addCit(n1, "Ch. 7: Primacy of the Right Hemisphere", "book", "master-emissary", 1);
  addCit(n1, "Note: \"Right Hemisphere Synthesis\"", "note", "right-hemisphere-synthesis", 0);

  GraphNode n2{"hemispheric-bias", "Hemispheric Bias", -210.0f, -110.0f, false, {}};
  addCit(n2, "Ch. 7: Primacy of the Right Hemisphere", "book", "master-emissary", 1);
  addCit(n2, "Note: \"Cognitive Architecture\"", "note", "cognitive-architecture", 0);

  GraphNode n3{"cognitive-architecture", "Cognitive Architecture", 220.0f, -20.0f, false, {}};
  addCit(n3, "Note: \"Cognitive Architecture\" (p. 204)", "note", "cognitive-architecture", 0);
  addCit(n3, "Note: \"The Machine Paradigm\" (Oct 12)", "note", "the-machine-paradigm", 0);

  GraphNode n4{"epistemology", "Epistemology", -120.0f, 180.0f, false, {}};
  addCit(n4, "Note: \"Cognitive Architecture\"", "note", "cognitive-architecture", 0);
  addCit(n4, "Ch. 8: The Triumph of the Left", "book", "master-emissary", 2);

  GraphNode n5{"technology-attention", "Technology & Attention", 150.0f, 195.0f, false, {}};
  addCit(n5, "Note: \"The Machine Paradigm\" (Oct 12)", "note", "the-machine-paradigm", 0);
  addCit(n5, "Ep. 42 — Attention & E-Ink", "transcript", "ep42-attention-eink", 0);

  GraphNode n6{"neural-plasticity", "Neural Plasticity", 340.0f, -160.0f, false, {}};
  addCit(n6, "Note: \"Cognitive Architecture\"", "note", "cognitive-architecture", 0);

  GraphNode n7{"active-recall", "Active Recall", 340.0f, 140.0f, false, {}};
  addCit(n7, "Note: \"Reading Reflections\"", "note", "reading-reflections", 0);

  GraphNode n8{"embodied-cognition", "Embodied Cognition", -330.0f, 40.0f, false, {}};
  addCit(n8, "Note: \"Right Hemisphere Synthesis\"", "note", "right-hemisphere-synthesis", 0);

  GraphNode n9{"divided-attention", "Divided Attention", -290.0f, 230.0f, false, {}};
  addCit(n9, "Note: \"Right Hemisphere Synthesis\"", "note", "right-hemisphere-synthesis", 0);

  nodes_ = {n0, n1, n2, n3, n4, n5, n6, n7, n8, n9};
  edges_ = {
      {"gestalt-perception", "master-emissary"},
      {"gestalt-perception", "hemispheric-bias"},
      {"gestalt-perception", "cognitive-architecture"},
      {"gestalt-perception", "epistemology"},
      {"gestalt-perception", "technology-attention"},
      {"hemispheric-bias", "master-emissary"},
      {"hemispheric-bias", "cognitive-architecture"},
      {"master-emissary", "cognitive-architecture"},
      {"cognitive-architecture", "technology-attention"},
      {"cognitive-architecture", "neural-plasticity"},
      {"cognitive-architecture", "active-recall"},
      {"epistemology", "technology-attention"},
      {"gestalt-perception", "embodied-cognition"},
      {"embodied-cognition", "hemispheric-bias"},
      {"epistemology", "divided-attention"},
      {"divided-attention", "technology-attention"},
  };
  saveGraph();
}

void DataStore::saveGraph() {
  JsonDocument doc;
  JsonArray na = doc["nodes"].to<JsonArray>();
  for (const auto& n : nodes_) {
    JsonObject obj = na.add<JsonObject>();
    obj["id"] = n.id;
    obj["title"] = n.title;
    obj["x"] = n.x;
    obj["y"] = n.y;
    obj["primary"] = n.primary;
    JsonArray ca = obj["citations"].to<JsonArray>();
    for (const auto& c : n.citations) {
      JsonObject co = ca.add<JsonObject>();
      co["label"] = c.label;
      co["kind"] = c.kind;
      co["target"] = c.target;
      co["chapterIndex"] = c.chapterIndex;
    }
  }
  JsonArray ea = doc["edges"].to<JsonArray>();
  for (const auto& e : edges_) {
    JsonObject eo = ea.add<JsonObject>();
    eo["from"] = e.fromId;
    eo["to"] = e.toId;
  }
  std::string out;
  serializeJsonPretty(doc, out);
  writeFileText(fs::path(dataDir_) / "graph.json", out);
}

void DataStore::addOrConnectNode(const std::string& title, const std::string& connectToTitle,
                                 const GraphCitation& citation) {
  std::string clean = trimStr(title);
  if (clean.empty()) return;
  std::string id = slugify(clean);

  auto findByIdOrTitle = [&](const std::string& q) -> GraphNode* {
    std::string ql = toLowerAscii(q);
    std::string qslug = slugify(q);
    for (auto& n : nodes_) {
      if (n.id == qslug || toLowerAscii(n.title) == ql) return &n;
    }
    return nullptr;
  };

  GraphNode* node = findByIdOrTitle(clean);
  if (!node) {
    float angle = static_cast<float>(nodes_.size()) * 1.15f;
    float radius = 210.0f + static_cast<float>((nodes_.size() % 3) * 75);
    GraphNode created;
    created.id = id;
    created.title = clean;
    created.x = std::cos(angle) * radius;
    created.y = std::sin(angle) * radius;
    nodes_.push_back(std::move(created));
    node = &nodes_.back();
  }

  if (!citation.label.empty()) {
    bool exists = false;
    for (const auto& c : node->citations) {
      if (c.label == citation.label) {
        exists = true;
        break;
      }
    }
    if (!exists) node->citations.push_back(citation);
  }

  if (!connectToTitle.empty()) {
    GraphNode* target = findByIdOrTitle(connectToTitle);
    if (!target && !nodes_.empty()) target = &nodes_.front();
    if (target && target->id != node->id) {
      bool edgeExists = false;
      for (const auto& e : edges_) {
        if ((e.fromId == node->id && e.toId == target->id) ||
            (e.fromId == target->id && e.toId == node->id)) {
          edgeExists = true;
          break;
        }
      }
      if (!edgeExists) edges_.push_back({node->id, target->id});
    }
  }

  ++pendingSyncCount_;
  saveGraph();
}

bool DataStore::deleteGraphNode(size_t idx) {
  if (idx >= nodes_.size()) return false;
  std::string delId = nodes_[idx].id;
  nodes_.erase(nodes_.begin() + static_cast<ptrdiff_t>(idx));
  edges_.erase(std::remove_if(edges_.begin(), edges_.end(), [&](const GraphEdge& e) {
                 return e.fromId == delId || e.toId == delId;
               }),
               edges_.end());
  saveGraph();
  return true;
}

void DataStore::loadFlashcards(bool firstRun) {
  cards_.clear();
  fs::path fp = fs::path(dataDir_) / "flashcards.json";
  std::string raw;
  if (readFileText(fp, raw)) {
    JsonDocument doc;
    if (deserializeJson(doc, raw) == DeserializationError::Ok && doc["cards"].is<JsonArrayConst>()) {
      for (JsonObjectConst c : doc["cards"].as<JsonArrayConst>()) {
        Flashcard fc;
        fc.id = c["id"] | "";
        fc.topic = c["concept"] | "";
        fc.question = c["question"] | "";
        fc.answer = c["answer"] | "";
        fc.context = c["context"] | "";
        fc.intervalMinutes = c["intervalMinutes"] | 10;
        fc.reps = c["reps"] | 0;
        fc.ease = c["ease"] | 2.5f;
        fc.nextDueEpoch = c["nextDueEpoch"] | 0ull;
        if (!fc.question.empty()) cards_.push_back(std::move(fc));
      }
      return;
    }
  }
  if (!firstRun) return;

  cards_ = {
      {"c1", "CONCEPT: NEURAL PLASTICITY",
       "How does the right hemisphere process novel gestalt experiences according to Chapter 7?",
       "Prioritizes holistic, unparsed sensory input before left-hemisphere categorization.",
       "Connects to your note on Cognitive Architecture (p. 204).", 1440, 1, 2.5f, 0},
      {"c2", "CONCEPT: HEMISPHERIC BIAS",
       "What distinguishes left-hemisphere attention from right-hemisphere vigilance?",
       "The left focuses narrowly on what it already expects to grasp; the right holds broad, open attention for what is new.",
       "The Master and His Emissary — Ch. 1 & Ch. 7.", 2880, 2, 2.6f, 0},
      {"c3", "CONCEPT: THE MACHINE PARADIGM",
       "Why does McGilchrist warn against treating living systems solely as mechanical assemblies?",
       "Mechanistic decomposition discards context, implicit meaning, and relational depth that only gestalt awareness preserves.",
       "Note: \"The Machine Paradigm\" (Oct 12).", 1440, 1, 2.5f, 0},
      {"c4", "CONCEPT: E-INK COGNITION",
       "How does reflective E-Ink reading support deep comprehension compared with backlit feeds?",
       "Zero-glare static pages eliminate saccadic micro-distractions and preserve spatial memory of the page.",
       "Ep. 42 — Attention, E-Ink & The Divided Brain.", 1440, 1, 2.5f, 0},
      {"c5", "CONCEPT: ACTIVE RECALL",
       "Why is spaced active recall more durable than passive rereading?",
       "Retrieval effort strengthens memory consolidation pathways and reveals conceptual gaps immediately.",
       "Note: \"Reading Reflections\".", 2880, 2, 2.5f, 0},
      {"c6", "CONCEPT: METAPHOR & MEANING",
       "Which hemisphere enables metaphor comprehension before literal analysis?",
       "The right hemisphere grasps implicit, embodied metaphor and contextual resonance prior to literal decoding.",
       "The Master and His Emissary — Ch. 7.", 1440, 1, 2.4f, 0},
  };
  saveFlashcards();
}

void DataStore::saveFlashcards() {
  JsonDocument doc;
  JsonArray arr = doc["cards"].to<JsonArray>();
  for (const auto& c : cards_) {
    JsonObject obj = arr.add<JsonObject>();
    obj["id"] = c.id;
    obj["concept"] = c.topic;
    obj["question"] = c.question;
    obj["answer"] = c.answer;
    obj["context"] = c.context;
    obj["intervalMinutes"] = c.intervalMinutes;
    obj["reps"] = c.reps;
    obj["ease"] = c.ease;
    obj["nextDueEpoch"] = c.nextDueEpoch;
  }
  std::string out;
  serializeJsonPretty(doc, out);
  writeFileText(fs::path(dataDir_) / "flashcards.json", out);
}

void DataStore::reviewFlashcard(size_t idx, int rating) {
  if (idx >= cards_.size()) return;
  Flashcard& c = cards_[idx];
  if (rating == 0) {
    c.reps = 0;
    c.intervalMinutes = 1;
    c.ease = std::max(1.3f, c.ease - 0.2f);
  } else if (rating == 1) {
    c.intervalMinutes = 10;
    c.ease = std::max(1.3f, c.ease - 0.1f);
  } else if (rating == 2) {
    c.reps += 1;
    c.intervalMinutes = (c.reps <= 1) ? 2880 : static_cast<int>(c.intervalMinutes * c.ease);
  } else {
    c.reps += 1;
    c.ease = std::min(3.2f, c.ease + 0.15f);
    c.intervalMinutes = (c.reps <= 1) ? 5760 : static_cast<int>(c.intervalMinutes * (c.ease + 0.3f));
  }
  c.nextDueEpoch = static_cast<uint64_t>(std::time(nullptr)) + static_cast<uint64_t>(c.intervalMinutes) * 60ull;
  ++pendingSyncCount_;
  saveFlashcards();
}

void DataStore::addFlashcard(const std::string& topic, const std::string& question,
                             const std::string& answer, const std::string& context) {
  Flashcard fc;
  fc.id = "c" + std::to_string(cards_.size() + 1) + "_" + std::to_string(static_cast<long long>(std::time(nullptr)));
  fc.topic = topic;
  fc.question = question;
  fc.answer = answer;
  fc.context = context;
  fc.intervalMinutes = 10;
  cards_.push_back(std::move(fc));
  ++pendingSyncCount_;
  saveFlashcards();
}

bool DataStore::deleteFlashcard(size_t idx) {
  if (idx >= cards_.size()) return false;
  cards_.erase(cards_.begin() + static_cast<ptrdiff_t>(idx));
  saveFlashcards();
  return true;
}

std::string DataStore::exportAnkiTsv() {
  std::ostringstream oss;
  for (const auto& c : cards_) {
    auto cleanField = [](std::string s) {
      for (char& ch : s) {
        if (ch == '\t' || ch == '\n' || ch == '\r') ch = ' ';
      }
      return s;
    };
    oss << cleanField(c.question) << "\t" << cleanField(c.answer) << "\t" << cleanField(c.topic) << "\n";
  }
  fs::path outPath = fs::path(vaultDir_) / "anki_export.tsv";
  writeFileText(outPath, oss.str());
  return outPath.string();
}

std::vector<std::string> DataStore::extractWikiLinks(const std::string& body) const {
  std::vector<std::string> links;
  size_t pos = 0;
  while (true) {
    size_t b = body.find("[[", pos);
    if (b == std::string::npos) break;
    size_t e = body.find("]]", b + 2);
    if (e == std::string::npos) break;
    std::string inner = trimStr(body.substr(b + 2, e - (b + 2)));
    if (!inner.empty() && std::find(links.begin(), links.end(), inner) == links.end()) {
      links.push_back(std::move(inner));
    }
    pos = e + 2;
  }
  return links;
}

void DataStore::reloadNotes() {
  notes_.clear();
  fs::path notesDir = fs::path(dataDir_) / "notes";
  std::error_code ec;
  if (!fs::is_directory(notesDir, ec)) return;
  for (const auto& entry : fs::directory_iterator(notesDir, ec)) {
    if (!entry.is_regular_file()) continue;
    if (entry.path().extension() != ".md") continue;
    std::string body;
    if (!readFileText(entry.path(), body)) continue;
    NoteItem item;
    item.id = entry.path().stem().string();
    item.title = item.id;
    // Extract first H1 header as title
    std::istringstream iss(body);
    std::string line;
    while (std::getline(iss, line)) {
      std::string tr = trimStr(line);
      if (tr.rfind("# ", 0) == 0) {
        item.title = trimStr(tr.substr(2));
        break;
      }
    }
    item.updatedDate = currentDateLabel();
    item.body = std::move(body);
    item.wikiLinks = extractWikiLinks(item.body);
    notes_.push_back(std::move(item));
  }
  std::sort(notes_.begin(), notes_.end(), [](const NoteItem& a, const NoteItem& b) {
    return a.title < b.title;
  });
}

NoteItem* DataStore::findNoteById(const std::string& id) {
  for (auto& n : notes_) {
    if (n.id == id) return &n;
  }
  return nullptr;
}

NoteItem* DataStore::findNoteByTitle(const std::string& title) {
  std::string tl = toLowerAscii(title);
  for (auto& n : notes_) {
    if (toLowerAscii(n.title) == tl || n.id == slugify(title)) return &n;
  }
  return nullptr;
}

std::string DataStore::createOrUpdateNote(const std::string& idOrEmpty, const std::string& title,
                                          const std::string& body, bool appendIfTitleExists) {
  std::string cleanTitle = trimStr(title);
  if (cleanTitle.empty()) cleanTitle = "Untitled Note";
  std::string id = idOrEmpty.empty() ? slugify(cleanTitle) : idOrEmpty;

  fs::path p = fs::path(dataDir_) / "notes" / (id + ".md");
  std::string finalBody = body;
  if (appendIfTitleExists && fs::exists(p)) {
    std::string existing;
    if (readFileText(p, existing)) {
      finalBody = existing + "\n\n" + body;
    }
  } else if (finalBody.rfind("# ", 0) != 0) {
    finalBody = "# " + cleanTitle + "\n\n" + finalBody;
  }
  writeFileText(p, finalBody);
  reloadNotes();

  // Connect any [[WikiLinks]] into the Knowledge Graph
  auto links = extractWikiLinks(finalBody);
  for (const auto& link : links) {
    addOrConnectNode(link, cleanTitle, {"Note: \"" + cleanTitle + "\"", "note", id, 0});
  }
  ++pendingSyncCount_;
  return id;
}

bool DataStore::deleteNote(const std::string& id) {
  if (id.empty()) return false;
  std::error_code ec;
  bool deleted = fs::remove(fs::path(dataDir_) / "notes" / (id + ".md"), ec);
  deleted = fs::remove(fs::path(vaultDir_) / "notes" / (id + ".md"), ec) || deleted;
  reloadNotes();
  return deleted;
}

void DataStore::reloadTranscripts() {
  transcripts_.clear();
  auto scanDir = [&](const fs::path& dir) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
      if (!entry.is_regular_file()) continue;
      std::string ext = toLowerAscii(entry.path().extension().string());
      if (ext != ".md" && ext != ".txt" && ext != ".srt") continue;
      std::string body;
      if (!readFileText(entry.path(), body)) continue;
      TranscriptItem tr;
      tr.id = entry.path().stem().string();
      tr.title = tr.id;
      tr.duration = "Transcript";
      tr.sourcePath = entry.path().string();
      std::istringstream iss(body);
      std::string line;
      while (std::getline(iss, line)) {
        std::string t = trimStr(line);
        if (t.rfind("# ", 0) == 0) {
          tr.title = trimStr(t.substr(2));
        } else if (t.rfind("Duration:", 0) == 0) {
          tr.duration = t;
          break;
        }
      }
      tr.body = std::move(body);
      transcripts_.push_back(std::move(tr));
    }
  };
  scanDir(fs::path(dataDir_) / "transcripts");
  scanDir(fs::path(booksDir_) / "Transcripts");
  scanDir(fs::path(vaultDir_) / "transcripts");
}

void DataStore::loadHistory(bool firstRun) {
  history_.clear();
  std::string raw;
  if (readFileText(fs::path(dataDir_) / "history.json", raw)) {
    JsonDocument doc;
    if (deserializeJson(doc, raw) == DeserializationError::Ok && doc["items"].is<JsonArrayConst>()) {
      for (JsonObjectConst h : doc["items"].as<JsonArrayConst>()) {
        history_.push_back({h["timestamp"] | "", h["kind"] | "", h["title"] | "", h["summary"] | ""});
      }
      return;
    }
  }
  if (!firstRun) return;
  history_ = {
      {"11:34 AM", "Synthesis", "Right Hemisphere Primacy", "Gestalt processing vs. analytical division (Ch. 7)."},
      {"11:18 AM", "Capture", "Neural Plasticity", "Linked to Cognitive Architecture (p. 204)."},
      {"10:52 AM", "Query", "The Machine Paradigm", "Cross-referenced 3 notes in Second Brain."},
  };
}

bool DataStore::deleteTranscript(size_t idx) {
  if (idx >= transcripts_.size()) return false;
  std::error_code ec;
  bool removed = false;
  if (!transcripts_[idx].sourcePath.empty()) {
    removed = fs::remove(fs::path(transcripts_[idx].sourcePath), ec);
  }
  reloadTranscripts();
  return removed;
}

int DataStore::clearGeneratedData() {
  int removedCount = 0;
  auto clearDocsInDir = [&](const fs::path& dir) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return;
    std::vector<fs::path> toDelete;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
      if (!entry.is_regular_file(ec)) continue;
      std::string ext = toLowerAscii(entry.path().extension().string());
      if (ext == ".md" || ext == ".txt" || ext == ".srt") {
        toDelete.push_back(entry.path());
      }
    }
    for (const auto& p : toDelete) {
      if (fs::remove(p, ec)) ++removedCount;
    }
  };

  clearDocsInDir(fs::path(dataDir_) / "notes");
  clearDocsInDir(fs::path(dataDir_) / "transcripts");
  clearDocsInDir(fs::path(vaultDir_) / "notes");
  clearDocsInDir(fs::path(vaultDir_) / "transcripts");
  {
    std::error_code ec;
    if (fs::remove(fs::path(vaultDir_) / "knowledge_graph.md", ec)) ++removedCount;
    if (fs::remove(fs::path(vaultDir_) / "anki_export.tsv", ec)) ++removedCount;
  }

  removedCount += static_cast<int>(nodes_.size() + cards_.size() + history_.size());
  nodes_.clear();
  edges_.clear();
  cards_.clear();
  history_.clear();
  chat_.clear();
  chat_.push_back({false, "Clara AIOS Copilot ready. Workspace cleared.", "0 nodes"});
  pendingSyncCount_ = 0;

  saveGraph();
  saveFlashcards();
  saveHistory();
  config_.hideSampleBook = true;
  saveConfig();
  writeFileText(fs::path(dataDir_) / ".initialized", "1\n");
  reloadNotes();
  reloadTranscripts();
  return removedCount;
}

void DataStore::saveHistory() {
  JsonDocument doc;
  JsonArray arr = doc["items"].to<JsonArray>();
  size_t limit = std::min<size_t>(history_.size(), 30);
  for (size_t i = 0; i < limit; ++i) {
    JsonObject obj = arr.add<JsonObject>();
    obj["timestamp"] = history_[i].timestamp;
    obj["kind"] = history_[i].kind;
    obj["title"] = history_[i].title;
    obj["summary"] = history_[i].summary;
  }
  std::string out;
  serializeJsonPretty(doc, out);
  writeFileText(fs::path(dataDir_) / "history.json", out);
}

void DataStore::addHistory(const std::string& kind, const std::string& title, const std::string& summary) {
  history_.insert(history_.begin(), {currentTimeLabel(), kind, title, summary});
  if (history_.size() > 30) history_.resize(30);
  saveHistory();
}

int DataStore::syncVault() {
  int exported = 0;
  for (const auto& n : notes_) {
    if (writeFileText(fs::path(vaultDir_) / "notes" / (n.id + ".md"), n.body)) {
      ++exported;
    }
  }
  std::ostringstream graphMd;
  graphMd << "# Clara AIOS Knowledge Graph Summary\n\n";
  for (const auto& n : nodes_) {
    graphMd << "- **" << n.title << "** (" << n.citations.size() << " citations)\n";
  }
  if (writeFileText(fs::path(vaultDir_) / "knowledge_graph.md", graphMd.str())) {
    ++exported;
  }
  exportAnkiTsv();
  ++exported;
  pendingSyncCount_ = 0;
  return exported;
}

}  // namespace clara
