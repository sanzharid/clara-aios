#include "core/Dictionary.h"

#include "core/BookSearch.h"
#include "miniz.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

// Made by tools/make_dictionary.py, which describes the format. build.py passes the path.
__asm__(
#if defined(_WIN32)
    ".section .rdata,\"dr\"\n"
#else
    ".section .rodata.clara_dictionary,\"a\"\n"
#endif
    ".balign 8\n"
    ".globl clara_dictionary\n"
    "clara_dictionary:\n"
    ".incbin \"" CLARA_DICTIONARY_FILE "\"\n"
    ".globl clara_dictionary_end\n"
    "clara_dictionary_end:\n"
    ".byte 0\n"
    ".text\n");

extern "C" const unsigned char clara_dictionary[];
extern "C" const unsigned char clara_dictionary_end[];

namespace clara {

namespace {

struct Block {
  uint32_t offset = 0, packed = 0, size = 0;
  std::string first;
};

uint32_t readU32(const unsigned char* p) {
  return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

struct Index {
  std::vector<Block> blocks;
  const unsigned char* data = nullptr;
  Index() {
    const unsigned char* p = clara_dictionary;
    if (clara_dictionary_end - p < 12 || std::memcmp(p, "CLRDICT1", 8) != 0) return;
    const uint32_t count = readU32(p + 8);
    p += 12;
    for (uint32_t i = 0; i < count; ++i) {
      const size_t len = p[12];
      blocks.push_back({readU32(p), readU32(p + 4), readU32(p + 8),
                        std::string(reinterpret_cast<const char*>(p + 13), len)});
      p += 13 + len;
    }
    data = p;
  }
};

bool findExact(const std::string& word, std::string& text) {
  static const Index index;
  auto it = std::upper_bound(index.blocks.begin(), index.blocks.end(), word,
                             [](const std::string& w, const Block& b) { return w < b.first; });
  if (it == index.blocks.begin()) return false;
  --it;
  // Words that are looked up together are usually in different blocks; keep only the last one.
  static std::string raw;
  static const Block* rawBlock = nullptr;
  if (rawBlock != &*it) {
    raw.assign(it->size, '\0');
    rawBlock = nullptr;
    if (tinfl_decompress_mem_to_mem(raw.data(), raw.size(), index.data + it->offset, it->packed, 0) != it->size) return false;
    rawBlock = &*it;
  }
  const std::string key = word + "\t";
  size_t at = raw.compare(0, key.size(), key) == 0 ? 0 : raw.find("\n" + key);
  if (at == std::string::npos) return false;
  if (raw[at] == '\n') ++at;
  at += key.size();
  text = raw.substr(at, raw.find('\n', at) - at);
  return true;
}

bool find(const std::string& word, std::string& headword, std::string& text) {
  if (word.empty() || !findExact(word, text)) return false;
  headword = word;
  if (text[0] == '=' && text.find('\v') == std::string::npos) {
    headword = text.substr(1);
    if (!findExact(headword, text)) return false;
  }
  std::string out;
  for (size_t i = 0; i <= text.size();) {
    const size_t end = std::min(text.find('\v', i), text.size());
    std::string line = text.substr(i, end - i);
    if (line[0] == '=') {
      const std::string base = line.substr(1);
      std::string entry;
      findExact(base, entry);
      entry.erase(std::min(entry.find("\v="), entry.size()));  // one step is enough
      line = "Form of “" + base + "”\v" + entry;
    }
    out += (out.empty() ? "" : "\v") + line;
    i = end + 1;
  }
  std::replace(out.begin(), out.end(), '\v', '\n');
  text = std::move(out);
  return true;
}

}  // namespace

bool lookupWord(const std::string& raw, std::string& headword, std::string& definition) {
  std::string w = foldText(raw);
  if (w.size() > 2 && w.compare(w.size() - 2, 2, "'s") == 0) w.erase(w.size() - 2);
  if (find(w, headword, definition)) return true;

  static constexpr const char* kRules[][2] = {
      {"ies", "y"}, {"ied", "y"}, {"ves", "f"}, {"es", "e"}, {"es", ""}, {"s", ""},   {"ed", "e"}, {"ed", ""},
      {"ing", "e"}, {"ing", ""}, {"er", "e"},  {"er", ""},  {"est", "e"}, {"est", ""}, {"ily", "y"}, {"ly", ""}};
  for (const auto& r : kRules) {
    const size_t n = std::strlen(r[0]);
    if (w.size() < n + 2 || w.compare(w.size() - n, n, r[0]) != 0) continue;
    std::string base = w.substr(0, w.size() - n) + r[1];
    if (find(base, headword, definition)) return true;
    // "stopped" -> "stop"
    const size_t k = base.size();
    if (r[1][0] == '\0' && k > 3 && base[k - 1] == base[k - 2]) {
      base.pop_back();
      if (find(base, headword, definition)) return true;
    }
  }
  return false;
}

}  // namespace clara
