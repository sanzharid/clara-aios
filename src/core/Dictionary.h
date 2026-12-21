#pragma once

#include <string>

namespace clara {

// The English dictionary (WordNet) that is compiled into the app.
// Finds a word, or the base form of an inflected one ("went" -> "go", "boxes" -> "box").
bool lookupWord(const std::string& word, std::string& headword, std::string& definition);

}  // namespace clara
