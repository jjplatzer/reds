#include "booster.h"

#include <QCoreApplication>
#include <QTemporaryFile>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace {
void require(bool condition) {
  if (!condition) throw std::runtime_error("Unexpected speech context or bias");
}

void testTrie() {
  stars::stt::PhraseBooster trie;
  trie.insert(std::array{1, 2, 3, 4}, 2);
  trie.insert(std::array{2, 3}, 1);
  trie.insert(std::array{1, 2, 3, 4}, 2);
  trie.insert(std::array{1, 2, 5}, 2);
  trie.insert(std::array{1, 2, 6}, 2);
  trie.insert(std::array{1, 2, 7}, 2);
  const float inf = std::numeric_limits<float>::infinity();
  std::array<float, 8> scores{0, 0, 0, 0, 0, -inf, inf, 0};
  std::array<whisper_token_data, 4> history{};
  for (int i = 0; i < 4; ++i) history[i].id = i;
  auto prefix = std::span(history);
  auto logits = std::span(scores).first(7);
  trie.apply({}, logits, 1);
  trie.apply(prefix.first(2), logits, 1);
  require(scores[1] == 0 && scores[2] == 0);
  trie.apply(prefix.first(3), logits, 0);
  require(scores[3] == 0);
  trie.apply(prefix.first(3), logits, 1);
  require(scores[3] == 1 && scores[5] == -inf && scores[6] == inf &&
          scores[7] == 0);
  trie.apply(prefix, logits, 0.5f);
  require(scores[4] == 0.5f);
  trie.apply(prefix.first(3), logits, 1);
  require(scores[3] == 2);
  trie.insert(std::array{1, 2, 3}, 2, true);
  trie.apply({}, logits, 1, 0.25f);
  require(scores[1] == 0.25f && scores[2] == 0);
  trie.apply(prefix.first(1), logits, 1, 0.25f);
  require(scores[1] == 0.25f);
}

void testCandidates() {
  using namespace stars::stt;
  Context context;
  require(phrases(context).isEmpty());
  context.airport = "KIAH";
  context.aircraft = {{"UAL4510", "UAL4510", {}}, {"AAL123", "DAL456", {}}};
  QTemporaryFile file;
  require(file.open());
  file.write(
      R"({"icao":"KIAH","frequencies":[{"frequency":"119.100"},{"frequency":"400.0"}]}
{"icao":"KJFK","frequencies":[{"frequency":"125.300"}]}
)");
  file.close();
  loadLocalData(context, file.fileName());
  require(context.frequencies == QStringList{"119.1"});
  const auto items = phrases(context);
  require(items.contains(Phrase{"United", "4510", true}));
  require(!items.contains(Phrase{"American", "123"}));
  require(items.contains(Phrase{"tower", "119.1"}));
  require(items.contains(Phrase{"runway", "8R"}));
  require(items.contains(Phrase{"direct", "JELLI"}));
}
}  // namespace
int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  testTrie();
  testCandidates();
}
