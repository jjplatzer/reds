#include "booster.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace stars::stt {
void PhraseBooster::insert(std::span<const whisper_token> tokens,
                           int cue_length, bool airline) {
  if (cue_length < 1 || cue_length >= int(tokens.size())) return;
  int node = 0;
  for (int i = 0; i < int(tokens.size()); ++i) {
    auto [it, created] =
        nodes_[node].next.try_emplace(tokens[i], int(nodes_.size()));
    node = it->second;
    if (created) nodes_.emplace_back();
    if (i == 0 && airline) nodes_[node].airline = true;
    if (i >= cue_length) nodes_[node].boost = true;
  }
  depth_ = std::max(depth_, int(tokens.size()));
}

void PhraseBooster::add(whisper_context* model, const Phrase& phrase) {
  if (phrase.cue.isEmpty() || phrase.value.isEmpty()) return;
  QStringList values{phrase.value};
  auto title = phrase.value.toLower();
  title[0] = title[0].toUpper();
  if (title != phrase.value) values.append(title);
  auto other = phrase.cue;
  other[0] = other[0].isUpper() ? other[0].toLower() : other[0].toUpper();
  const auto limit = std::min(whisper_n_vocab(model), whisper_token_eot(model));
  for (const auto& cue : {phrase.cue, other}) {
    for (const auto& prefix : {cue, " " + cue}) {
      std::array<whisper_token, 64> ids{};
      const int n = whisper_tokenize(model, prefix.toUtf8().constData(),
                                     ids.data(), ids.size());
      if (n <= 0 || n >= int(ids.size())) continue;
      for (const auto& value : values) {
        const int count =
            whisper_tokenize(model, (" " + value).toUtf8().constData(),
                             ids.data() + n, int(ids.size()) - n);
        if (count <= 0) continue;
        auto tokens = std::span(ids).first(n + count);
        if (std::ranges::all_of(
                tokens, [limit](int id) { return id >= 0 && id < limit; }))
          insert(tokens, n, phrase.airline);
      }
    }
  }
}

void PhraseBooster::apply(std::span<const whisper_token_data> history,
                          std::span<float> logits, float strength,
                          float opener) const {
  // At segment start only. No recurring boost for common subword fragments.
  if (opener > 0 && std::isfinite(opener) &&
      (history.empty() || history.back().id >= int(logits.size()))) {
    for (const auto& [id, child] : nodes_[0].next) {
      if (nodes_[child].airline && id >= 0 && id < int(logits.size()) &&
          std::isfinite(logits[id]))
        logits[id] += opener;
    }
    return;
  }
  if (!(strength > 0) || !std::isfinite(strength)) return;
  // Only the longest matching suffix with continuations gets a vote.
  for (int len = std::min(depth_ - 1, int(history.size())); len > 0; --len) {
    int node = 0;
    for (const auto& token : history.last(len)) {
      const auto& edges = nodes_[node].next;
      const auto it = edges.find(token.id);
      if (it == edges.end()) {
        node = -1;
        break;
      }
      node = it->second;
    }
    if (node < 0) continue;
    bool matched = false;
    for (const auto& [id, child] : nodes_[node].next) {
      if (!nodes_[child].boost || id < 0 || id >= int(logits.size())) continue;
      matched = true;
      if (std::isfinite(logits[id])) logits[id] += strength;
    }
    if (matched) return;
  }
}
}  // namespace stars::stt
