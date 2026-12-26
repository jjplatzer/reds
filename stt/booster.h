#pragma once

#include <whisper.h>

#include <span>
#include <unordered_map>
#include <vector>

#include "context.h"

namespace stars::stt {
// Immutable during whisper_full. Each beam supplies its own history.
class PhraseBooster {
 public:
  void add(whisper_context* model, const Phrase& phrase);
  void insert(std::span<const whisper_token> tokens, int cue_length,
              bool airline = false);
  void apply(std::span<const whisper_token_data> history,
             std::span<float> logits, float strength, float opener = 0) const;
  bool empty() const { return nodes_.size() == 1; }

 private:
  struct Node {
    std::unordered_map<whisper_token, int> next;
    bool boost = false;
    bool airline = false;
  };
  std::vector<Node> nodes_{1};
  int depth_ = 0;
};
}  // namespace stars::stt
