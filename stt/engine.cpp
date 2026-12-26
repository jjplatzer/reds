#include "engine.h"

#include <SDL3/SDL.h>
#include <whisper.h>

#include <QDebug>
#include <QFile>
#include <algorithm>
#include <cmath>

#include "booster.h"

namespace stars::stt {
Engine::Engine() : context_(nullptr, whisper_free) {}
Engine::~Engine() = default;

Result Engine::decode(const QString& model, const QByteArray& pcm, int rate,
                      std::atomic_bool& stop, const Context& context,
                      float strength, float opener) {
  if (!std::isfinite(opener) || opener < 0 || opener > 0.3f)
    return {{}, "Expected airline opener boost between 0 and 0.3."};
  if (!std::isfinite(strength) || strength < 0 || strength > 2)
    return {{}, "Expected boost between 0 and 2."};
  if (stop) return {};
  if ((rate != 8000 && rate != 16000) || pcm.size() % 2 ||
      pcm.size() < rate * 14 / 10 || pcm.size() > rate * 60)
    return {{}, "Expected 0.7–30 seconds of mono PCM."};
  auto padded = pcm;
  if (padded.size() < rate * 2)
    padded.append(QByteArray(rate * 2 - padded.size(), 0));
  const SDL_AudioSpec src{SDL_AUDIO_S16, 1, rate},
      dst{SDL_AUDIO_F32, 1, WHISPER_SAMPLE_RATE};
  Uint8* converted = nullptr;
  int length = 0;
  if (!SDL_ConvertAudioSamples(
          &src, reinterpret_cast<const Uint8*>(padded.constData()),
          int(padded.size()), &dst, &converted, &length))
    return {{}, QString::fromUtf8(SDL_GetError())};
  std::unique_ptr<Uint8, decltype(&SDL_free)> owner(converted, SDL_free);
  const auto* samples = reinterpret_cast<const float*>(converted);
  const int count = length / sizeof(float);
  if (!context_ || path_ != model) {
    context_.reset();
    auto options = whisper_context_default_params();
    context_.reset(whisper_init_from_file_with_params(
        QFile::encodeName(model).constData(), options));
    if (!context_) return {{}, "Unable to load Whisper model."};
    path_ = model;
  }
  if (stop) return {};
  auto params = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
  params.n_threads = std::min(4, params.n_threads);
  params.language = "en";
  params.no_context = true;
  params.temperature_inc = 0;
  params.greedy.best_of = 1;
  params.print_progress = params.print_timestamps = params.print_realtime =
      false;
  params.abort_callback = [](void* data) {
    return static_cast<std::atomic_bool*>(data)->load();
  };
  params.abort_callback_user_data = &stop;
  auto* ctx = context_.get();
  params.token_timestamps = true;
  struct Bias {
    PhraseBooster trie;
    float strength, opener;
    int limit;
  } bias{{},
         strength,
         opener,
         std::min(whisper_n_vocab(ctx), whisper_token_eot(ctx))};
  if (strength > 0 || opener > 0) {
    try {
      for (const auto& phrase : phrases(context)) {
        if (stop) return {};
        bias.trie.add(ctx, phrase);
      }
    } catch (const std::exception& e) {
      qWarning() << "Unable to prepare speech context:" << e.what();
      bias.trie = PhraseBooster{};
    }
    if (!bias.trie.empty()) {
      params.logits_filter_callback_user_data = &bias;
      params.logits_filter_callback = [](whisper_context*, whisper_state*,
                                         const whisper_token_data* tokens,
                                         int n, float* logits, void* data) {
        const auto& b = *static_cast<const Bias*>(data);
        b.trie.apply({tokens, size_t(n)}, {logits, size_t(b.limit)}, b.strength,
                     b.opener);
      };
    }
  }
  const int status = whisper_full(ctx, params, samples, count);
  if (stop) return {};
  if (status) return {{}, "Whisper transcription failed."};
  Result result;
  const auto duration = pcm.size() / (rate / 500);
  for (int i = 0; i < whisper_full_n_segments(ctx); ++i) {
    const auto begin = whisper_full_get_segment_t0(ctx, i) * 10;
    const auto end =
        std::min<qint64>(duration, whisper_full_get_segment_t1(ctx, i) * 10);
    const auto raw = QString::fromUtf8(whisper_full_get_segment_text(ctx, i));
    if (begin < 0 || begin >= end || raw.simplified().isEmpty()) continue;
    Segment segment{begin,
                    end,
                    raw.simplified(),
                    raw,
                    whisper_full_get_segment_no_speech_prob(ctx, i),
                    {},
                    {}};
    for (int j = 0; j < whisper_full_n_tokens(ctx, i); ++j) {
      const auto t = whisper_full_get_token_data(ctx, i, j);
      if (t.id < 0 || t.id >= bias.limit) continue;
      segment.tokens.append({t.id, whisper_full_get_token_text(ctx, i, j), t.p,
                             t.plog, t.t0 < 0 ? -1 : t.t0 * 10,
                             t.t1 < 0 ? -1 : t.t1 * 10});
    }
    try {
      segment.interpretation =
          interpret(segment.raw, context, segment.tokens, segment.no_speech);
    } catch (const std::exception& e) {
      qWarning() << "Unable to interpret transcription:" << e.what();
    }
    result.segments.append(std::move(segment));
  }
  return result;
}
}  // namespace stars::stt
