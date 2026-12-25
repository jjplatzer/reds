#include "engine.h"

#include <SDL3/SDL.h>
#include <whisper.h>

#include <QFile>
#include <algorithm>

namespace stars::stt {
Engine::Engine() : context_(nullptr, whisper_free) {}
Engine::~Engine() = default;

Result Engine::decode(const QString& model, const QByteArray& pcm, int rate,
                      std::atomic_bool& stop) {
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
  const int status = whisper_full(ctx, params, samples, count);
  if (stop) return {};
  if (status) return {{}, "Whisper transcription failed."};
  Result result;
  const auto duration = pcm.size() / (rate / 500);
  for (int i = 0; i < whisper_full_n_segments(ctx); ++i) {
    const auto begin = whisper_full_get_segment_t0(ctx, i) * 10;
    const auto end =
        std::min<qint64>(duration, whisper_full_get_segment_t1(ctx, i) * 10);
    auto text =
        QString::fromUtf8(whisper_full_get_segment_text(ctx, i)).simplified();
    if (begin >= 0 && begin < end && !text.isEmpty())
      result.segments.append({begin, end, text});
  }
  return result;
}
}  // namespace stars::stt
