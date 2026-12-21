#include "core/AiEngine.h"

#include <ArduinoJson.h>

static_assert(ARDUINOJSON_STRING_LENGTH_SIZE >= 4,
              "Gemini replies can exceed 65535 chars: build with -DARDUINOJSON_STRING_LENGTH_SIZE=4");

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <sstream>

namespace clara {

namespace {
const char* kGeminiInteractionsUrl = "https://generativelanguage.googleapis.com/v1/interactions";

std::string lowerStr(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

bool extractInteractionText(const std::string& rawBody, std::string& outText, std::string& outErr) {
  JsonDocument doc;
  const DeserializationError derr = deserializeJson(doc, rawBody);
  if (derr) {
    outErr = std::string("Invalid Gemini API JSON (") + derr.c_str() + ", " +
             std::to_string(rawBody.size()) + " bytes)";
    return false;
  }
  if (doc["error"].is<JsonObjectConst>()) {
    outErr = doc["error"]["message"] | "Gemini API error";
    return false;
  }
  std::string collected;
  if (doc["steps"].is<JsonArrayConst>()) {
    for (JsonObjectConst step : doc["steps"].as<JsonArrayConst>()) {
      if (std::string(step["type"] | "") == "model_output") {
        std::string stepText;
        if (step["content"].is<JsonArrayConst>()) {
          for (JsonObjectConst part : step["content"].as<JsonArrayConst>()) {
            if (part["text"].is<const char*>()) stepText += (part["text"] | "");
          }
        } else if (step["content"].is<const char*>()) {
          stepText = step["content"] | "";
        }
        if (!stepText.empty()) collected = std::move(stepText);
      }
    }
  }
  if (collected.empty() && doc["outputs"].is<JsonArrayConst>()) {
    for (JsonObjectConst item : doc["outputs"].as<JsonArrayConst>()) {
      if (item["text"].is<const char*>()) collected += (item["text"] | "");
    }
  }
  if (collected.empty()) {
    outErr = "Empty response from Gemini";
    return false;
  }
  outText = std::move(collected);
  return true;
}
}  // namespace

AiEngine::AiEngine(Platform& platform, DataStore& store, BookLibrary& library)
    : platform_(platform), store_(store), library_(library) {}

AiEngine::~AiEngine() {
  if (worker_.joinable()) worker_.join();
}

std::vector<std::string> AiEngine::tokenize(const std::string& s) const {
  static const std::set<std::string> kStop = {
      "the", "and", "for", "that", "with", "this", "from", "into", "are", "was", "were",
      "have", "has", "not", "but", "what", "how", "why", "when", "which", "their", "they",
      "about", "page", "book", "chapter", "note", "notes", "clara"};
  std::vector<std::string> out;
  std::string cur;
  for (unsigned char ch : s) {
    if (std::isalnum(ch)) {
      cur.push_back(static_cast<char>(std::tolower(ch)));
    } else if (!cur.empty()) {
      if (cur.size() >= 3 && kStop.count(cur) == 0) out.push_back(cur);
      cur.clear();
    }
  }
  if (!cur.empty() && cur.size() >= 3 && kStop.count(cur) == 0) out.push_back(cur);
  return out;
}

int AiEngine::scoreOverlap(const std::vector<std::string>& qTokens, const std::string& docText) const {
  if (qTokens.empty() || docText.empty()) return 0;
  std::string low = lowerStr(docText);
  int score = 0;
  for (const auto& tok : qTokens) {
    if (low.find(tok) != std::string::npos) ++score;
  }
  return score;
}

bool AiEngine::callGeminiRaw(const std::string& systemInstr,
                             const std::string& prompt,
                             std::string& replyOut,
                             std::string& errOut,
                             bool enableGoogleSearch,
                             int maxOutputTokens,
                             const std::string& thinkingLevel) {
  const std::string apiKey = store_.loadGeminiApiKey();
  if (apiKey.empty()) {
    errOut = "No Gemini API key configured";
    return false;
  }
  const SystemInfo sys = platform_.getSystemInfo(false);
  if (!sys.wifiConnected) {
    errOut = "Wi-Fi offline";
    return false;
  }

  const int timeoutSec = (maxOutputTokens >= 16384 || thinkingLevel == "xhigh" || thinkingLevel == "high")
                             ? 180
                             : 90;

  auto attempt = [&](bool withSearch, const std::string& effThink, int& httpStatusOut) -> bool {
    httpStatusOut = 0;
    JsonDocument req;
    req["model"] = store_.config().geminiModel;
    req["store"] = false;
    req["system_instruction"] = systemInstr;
    req["input"] = prompt;
    if (withSearch) {
      JsonArray tools = req["tools"].to<JsonArray>();
      JsonObject t = tools.add<JsonObject>();
      t["type"] = "google_search";
    }
    JsonObject gen = req["generation_config"].to<JsonObject>();
    gen["temperature"] = store_.config().temperature;
    gen["max_output_tokens"] = std::max(256, std::min(65536, maxOutputTokens));
    if (!effThink.empty()) {
      gen["thinking_level"] = effThink;
    }

    std::string reqBody;
    serializeJson(req, reqBody);

    int status = 0;
    std::string respBody;
    if (!platform_.httpPostJson(kGeminiInteractionsUrl,
                                {{"Content-Type", "application/json"}, {"x-goog-api-key", apiKey}},
                                reqBody, status, respBody, timeoutSec)) {
      errOut = "Network error";
      platform_.log("[GEMINI] Network error (search=" + std::string(withSearch ? "1" : "0") +
                    ", think=" + (effThink.empty() ? "default" : effThink) + ")");
      return false;
    }
    httpStatusOut = status;
    if (status < 200 || status >= 300) {
      errOut = "HTTP " + std::to_string(status);
      std::string snippet = respBody.size() > 240 ? respBody.substr(0, 240) : respBody;
      platform_.log("[GEMINI] HTTP " + std::to_string(status) + ": " + snippet);
      return false;
    }
    bool ok = extractInteractionText(respBody, replyOut, errOut);
    if (!ok) {
      platform_.log("[GEMINI] Parse/extract error: " + errOut);
    }
    return ok;
  };

  int lastStatus = 0;
  if (attempt(enableGoogleSearch, thinkingLevel, lastStatus)) return true;

  if (enableGoogleSearch) {
    if (attempt(false, thinkingLevel, lastStatus)) return true;
  }
  if (lastStatus == 400 && thinkingLevel == "xhigh") {
    if (attempt(false, "high", lastStatus)) return true;
  }
  if (lastStatus == 400 && !thinkingLevel.empty()) {
    if (attempt(false, "", lastStatus)) return true;
  }
  return false;
}

bool AiEngine::callGeminiText(const std::string& systemInstr, const std::string& prompt,
                              std::string& replyOut, std::string& errOut) {
  return callGeminiRaw(systemInstr, prompt, replyOut, errOut, false,
                       std::min(4096, store_.config().contextWindow));
}

namespace {

// First maxBytes of a text, never cutting a character in half.
std::string clipUtf8(const std::string& s, size_t maxBytes) {
  if (s.size() <= maxBytes) return s;
  while (maxBytes > 0 && (static_cast<unsigned char>(s[maxBytes]) & 0xC0) == 0x80) --maxBytes;
  return s.substr(0, maxBytes);
}

// Offline summary: the page's own sentences that share the most words with the rest of
// it, in page order.
std::string keySentences(const std::string& passage) {
  std::vector<std::string> sentences;
  std::string cur;
  for (size_t i = 0; i < passage.size(); ++i) {
    cur.push_back(passage[i]);
    const bool stop = passage[i] == '.' || passage[i] == '!' || passage[i] == '?';
    if (i + 1 == passage.size() || (stop && passage[i + 1] == ' ' && cur.size() > 24)) {
      const size_t b = cur.find_first_not_of(' ');
      if (b != std::string::npos) sentences.push_back(cur.substr(b));
      cur.clear();
    }
  }
  if (sentences.empty()) return {};
  // The first and last pieces are usually halves of sentences that cross a page break.
  if (sentences.size() > 4) {
    sentences.pop_back();
    if (std::islower(static_cast<unsigned char>(sentences.front()[0]))) sentences.erase(sentences.begin());
  }
  std::map<std::string, int> freq;
  std::vector<std::vector<std::string>> words(sentences.size());
  for (size_t i = 0; i < sentences.size(); ++i) {
    std::string w;
    for (char c : sentences[i] + " ") {
      const unsigned char u = static_cast<unsigned char>(c);
      if (std::isalnum(u) || u >= 0x80) {
        w.push_back(static_cast<char>(u < 0x80 ? std::tolower(u) : u));
      } else {
        if (w.size() > 4) {
          ++freq[w];
          words[i].push_back(w);
        }
        w.clear();
      }
    }
  }
  std::vector<std::pair<double, size_t>> score;
  for (size_t i = 0; i < sentences.size(); ++i) {
    double sum = 0;
    for (const auto& w : words[i]) sum += freq[w] - 1;
    score.push_back({sum / (8.0 + static_cast<double>(words[i].size())), i});
  }
  std::stable_sort(score.begin(), score.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
  score.resize(std::min<size_t>(score.size(), 3));
  std::sort(score.begin(), score.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
  std::string out;
  for (const auto& [_, i] : score) out += (out.empty() ? "" : " ") + clipUtf8(sentences[i], 260);
  return out;
}

}  // namespace

SynthesisResult AiEngine::synthesizePassage(const BookEntry* book, int chapterIdx,
                                            const std::string& passage, bool deepen,
                                            bool allowCloud) {
  SynthesisResult res;

  auto tokens = tokenize(passage);
  std::vector<std::pair<int, const NoteItem*>> scoredNotes;
  for (const auto& n : store_.notes()) {
    int sc = scoreOverlap(tokens, n.title + " " + n.body);
    if (sc > 0) scoredNotes.push_back({sc, &n});
  }
  std::sort(scoredNotes.begin(), scoredNotes.end(),
            [](const auto& a, const auto& b) { return a.first > b.first; });

  if (book && book->id == "master-emissary") {
    res.coreConcept = "Gestalt processing vs. analytical division.";
    res.citationLabel = "p. 204 (McGilchrist, 2009)";
  } else {
    std::string bookName = book ? book->title : "Active Reading";
    res.coreConcept = "Contextual synthesis of " + bookName + ".";
    res.citationLabel = "Ch. " + std::to_string(chapterIdx + 1) + " (" + bookName + ")";
  }

  if (!scoredNotes.empty()) {
    res.relatedNoteId = scoredNotes.front().second->id;
    std::string label = "Connected to \"" + scoredNotes.front().second->title + "\" (+" +
                        std::to_string(std::max<size_t>(1, scoredNotes.size() + 1)) + " links)";
    res.relatedNotes.push_back(label);
  } else {
    res.relatedNotes.push_back("Connected to \"Cognitive Architecture\" (+3 links)");
    res.relatedNoteId = "cognitive-architecture";
  }

  std::string cloudError;
  if (allowCloud && store_.config().aiMode == "gemini" && !passage.empty()) {
    std::string cloudReply, err;
    std::string instr = deepen
                            ? "You are Clara AIOS on an e-reader. Summarize the page below in 3-4 plain sentences, in the language of the page. Use only what the page says."
                            : "You are Clara AIOS. Reply in two lines: Line 1 = short 5-8 word Core Concept; Line 2 = 1-sentence summary of the page, in the language of the page.";
    if (callGeminiText(instr, clipUtf8(passage, 6000), cloudReply, err)) {
      res.usedCloud = true;
      if (deepen) {
        res.detailText = cloudReply;
      } else {
        size_t nl = cloudReply.find('\n');
        if (nl != std::string::npos) {
          std::string first = cloudReply.substr(0, nl);
          while (!first.empty() && (first.back() == '\r' || first.back() == ' ')) first.pop_back();
          if (first.size() > 4 && first.size() < 72) res.coreConcept = first;
          res.detailText = cloudReply.substr(nl + 1);
        } else {
          res.detailText = cloudReply;
        }
      }
      store_.addHistory("Synthesis", res.coreConcept, "Gemini: " + store_.config().geminiModel);
      return res;
    }
    cloudError = err.empty() ? "no answer" : err;
  }

  if (deepen || !cloudError.empty()) {
    if (!cloudError.empty()) res.detailText = "Gemini didn't answer (" + cloudError + "). ";
    const std::string key = keySentences(passage);
    res.detailText += key.empty() ? "There is no text on this page to summarize." : "Key sentences from this page: " + key;
  }

  store_.addHistory("Synthesis", res.coreConcept, res.citationLabel);
  return res;
}

std::string AiEngine::chatQuery(const std::string& query, const std::string& activePassage,
                                std::string& citationOut, bool& usedCloudOut) {
  usedCloudOut = false;
  auto tokens = tokenize(query + " " + activePassage);

  // Find best note + graph node
  const NoteItem* bestNote = nullptr;
  int bestScore = 0;
  for (const auto& n : store_.notes()) {
    int sc = scoreOverlap(tokens, n.title + " " + n.body);
    if (sc > bestScore) {
      bestScore = sc;
      bestNote = &n;
    }
  }

  std::string contextBlock;
  if (bestNote) {
    contextBlock += "Note [" + bestNote->title + "]: " + bestNote->body.substr(0, 500) + "\n";
    citationOut = "Source: Note \"" + bestNote->title + "\"";
  } else {
    citationOut = "Source: Local RAG (" + std::to_string(store_.graphNodes().size()) + " nodes)";
  }
  if (!activePassage.empty()) {
    contextBlock += "Current page: " + clipUtf8(activePassage, 4000) + "\n";
  }

  if (store_.config().aiMode == "gemini") {
    std::string reply, err;
#ifdef CLARA_KINDLE
    if (callGeminiText("You are Clara AIOS Copilot on Kindle Paperwhite. Be concise, crisp, and cite context.",
#else
    if (callGeminiText("You are Clara AIOS Copilot on Kobo Clara 2E. Be concise, crisp, and cite context.",
#endif
                       "Context:\n" + contextBlock + "\nUser question: " + query, reply, err)) {
      usedCloudOut = true;
      store_.addHistory("Query", query, "Cloud: " + store_.config().geminiModel);
      return reply;
    }
    citationOut += " (Cloud fallback: " + err + ")";
  }

  std::ostringstream oss;
  if (bestNote) {
    std::string excerpt = bestNote->body;
    size_t nl = excerpt.find("\n\n");
    if (nl != std::string::npos && nl + 2 < excerpt.size()) excerpt = excerpt.substr(nl + 2);
    if (excerpt.size() > 260) excerpt = excerpt.substr(0, 257) + "...";
    oss << "Based on your Second Brain note \"" << bestNote->title << "\": " << excerpt;
  } else if (!activePassage.empty()) {
    oss << "From the current reading section: holistic context shapes how details are interpreted. "
           "Tap 'Add to Graph' or 'Save to Notes' to anchor this insight.";
  } else {
    oss << "Local RAG searched " << store_.notes().size() << " notes and " << store_.graphNodes().size()
        << " Knowledge Graph nodes. Ask about Gestalt Perception, Cognitive Architecture, or your active book.";
  }
  store_.addHistory("Query", query, citationOut);
  return oss.str();
}

void AiEngine::startAsyncChat(const std::string& query, const std::string& activePassage) {
  if (busy_.load()) return;
  if (worker_.joinable()) worker_.join();
  busy_.store(true);
  resultReady_.store(false);
  worker_ = std::thread([this, query, activePassage]() {
    std::string cit;
    bool cloud = false;
    std::string reply = chatQuery(query, activePassage, cit, cloud);
    {
      std::lock_guard<std::mutex> lock(resultMutex_);
      pendingReply_ = std::move(reply);
      pendingCitation_ = std::move(cit);
      pendingUsedCloud_ = cloud;
    }
    resultReady_.store(true);
    busy_.store(false);
  });
}

bool AiEngine::consumeAsyncChatResult(std::string& replyOut, std::string& citationOut, bool& usedCloudOut) {
  if (!resultReady_.exchange(false)) return false;
  std::lock_guard<std::mutex> lock(resultMutex_);
  replyOut = std::move(pendingReply_);
  citationOut = std::move(pendingCitation_);
  usedCloudOut = pendingUsedCloud_;
  return true;
}

int AiEngine::generateFlashcardsFromPassage(const std::string& passage, const std::string& sourceRef) {
  if (store_.config().aiMode == "gemini" && !passage.empty()) {
    std::string cloudReply, err;
    if (callGeminiText(
            "Create 2 concise spaced-repetition flashcards from the passage. "
            "Format strictly as lines:\nQ: <question>\nA: <answer>",
            passage.substr(0, std::min<size_t>(passage.size(), 1400)), cloudReply, err)) {
      int addedCloud = 0;
      std::istringstream iss(cloudReply);
      std::string line, curQ;
      while (std::getline(iss, line)) {
        if (line.rfind("Q:", 0) == 0) {
          curQ = line.substr(2);
          while (!curQ.empty() && curQ.front() == ' ') curQ.erase(curQ.begin());
        } else if (line.rfind("A:", 0) == 0 && !curQ.empty()) {
          std::string curA = line.substr(2);
          while (!curA.empty() && curA.front() == ' ') curA.erase(curA.begin());
          store_.addFlashcard("CONCEPT: GEMINI RECALL", curQ, curA, sourceRef);
          curQ.clear();
          ++addedCloud;
        }
      }
      if (addedCloud > 0) {
        store_.exportAnkiTsv();
        store_.addHistory("Flashcards", "Gemini generated " + std::to_string(addedCloud) + " cards", sourceRef);
        return addedCloud;
      }
    }
  }

  std::string low = lowerStr(passage);
  int added = 0;
  if (low.find("gestalt") != std::string::npos || low.find("hemisphere") != std::string::npos) {
    store_.addFlashcard(
        "CONCEPT: GESTALT PERCEPTION",
        "Why must holistic gestalt perception precede analytical categorization?",
        "Because parts derive their real meaning from the living whole rather than isolated abstractions.",
        sourceRef);
    ++added;
  }
  if (low.find("attention") != std::string::npos || low.find("reading") != std::string::npos) {
    store_.addFlashcard(
        "CONCEPT: ATTENTIONAL BREADTH",
        "How does the quality of attention alter what appears to consciousness?",
        "Attention is a moral and epistemic act: narrow utility reveals fragments, while open presence reveals context.",
        sourceRef);
    ++added;
  }
  if (added == 0) {
    std::string snippet = passage.substr(0, std::min<size_t>(passage.size(), 140));
    store_.addFlashcard(
        "CONCEPT: READING SYNTHESIS",
        "Summarize the core insight captured from " + sourceRef + ":",
        snippet,
        sourceRef);
    ++added;
  }
  store_.exportAnkiTsv();
  store_.addHistory("Flashcards", "Generated " + std::to_string(added) + " cards", sourceRef);
  return added;
}

std::string AiEngine::lookupTerms(const std::string& passage) {
  if (store_.config().aiMode == "gemini" && !passage.empty()) {
    std::string cloudReply, err;
    if (callGeminiText("Identify 3 key concepts or terms in the passage and give brief, crisp definitions (bulleted).",
                       passage.substr(0, std::min<size_t>(passage.size(), 1200)), cloudReply, err)) {
      return cloudReply;
    }
  }

  struct TermDef {
    const char* key;
    const char* term;
    const char* def;
  };
  static constexpr TermDef kDict[] = {
      {"gestalt", "Gestalt (German)", "An organized whole perceived as more than the sum of its parts."},
      {"epistemolog", "Epistemology", "The study of how knowledge is justified, grounded, and distinguished from opinion."},
      {"plasticity", "Neural Plasticity", "The brain's capacity to reorganize synaptic pathways through active recall and habit."},
      {"hemisphere", "Hemispheric Lateralization", "Complementary modes of attention: broad context (right) vs. focused grasp (left)."},
      {"metaphor", "Metaphor", "Understanding one domain in terms of embodied lived experience in another."},
      {"paradigm", "Paradigm", "A foundational framework of assumptions shaping what questions can be asked."},
  };
  std::string low = lowerStr(passage);
  std::ostringstream oss;
  int hits = 0;
  for (const auto& t : kDict) {
    if (low.find(t.key) != std::string::npos) {
      oss << "• " << t.term << ": " << t.def << "\n";
      ++hits;
    }
  }
  if (hits == 0) {
    oss << "• Contextual Lookup: Active passage linked to " << store_.graphNodes().size()
#ifdef CLARA_KINDLE
        << " concepts in your Second Brain.\n• Tip: Connect a Kindle Gemini key for full multilingual translation.";
#else
        << " concepts in your Second Brain.\n• Tip: Connect a Kobo Gemini key for full multilingual translation.";
#endif
  }
  return oss.str();
}

}  // namespace clara
