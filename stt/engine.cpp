#include "engine.h"

#include <SDL3/SDL.h>
#include <llama.h>
#include <mtmd-helper.h>

#include <QFile>
#include <QFileInfo>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <numbers>
#include <numeric>
#include <vector>

#include "reranker.h"

namespace stars::stt {
struct Engine::Decoder {
  std::unique_ptr<llama_model, decltype(&llama_model_free)> model{
      nullptr, llama_model_free};
  std::unique_ptr<llama_context, decltype(&llama_free)> language{nullptr,
                                                                 llama_free};
  std::unique_ptr<mtmd_context, decltype(&mtmd_free)> audio{nullptr, mtmd_free};
};
Engine::Engine() = default;
Engine::~Engine() = default;

// WSOLA on mono S16. Crossfade 40 ms frames at 20 ms intervals, aligning
// the overlap within 10 ms of the desired input time to preserve pitch.
QByteArray stretchSpeech(const QByteArray& pcm, int rate, double speed) {
  if ((rate != 8000 && rate != 16000) || pcm.isEmpty() || pcm.size() % 2 ||
      pcm.size() > rate * 60 || !(speed >= .85 && speed <= 1.))
    return {};
  const int hop = rate / 50;
  const int radius = hop / 2;
  const int count = int(pcm.size() / sizeof(qint16));
  const int length = int(std::round(count / speed));
  std::vector<qint16> samples(count + 3 * hop);
  std::memcpy(samples.data(), pcm.constData(), pcm.size());
  std::vector<double> input(samples.begin(), samples.end());
  std::vector<double> output(length + 2 * hop), fade(hop);
  std::copy_n(input.begin(), 2 * hop, output.begin());
  for (int j = 0; j < hop; ++j)
    fade[j] = .5 - .5 * std::cos(std::numbers::pi * j / hop);
  for (int i = hop; i < length; i += hop) {
    auto reference = output.begin() + i;
    const auto energy =
        std::inner_product(reference, reference + hop, reference, 1.);
    const int center = int(std::round(i * speed));
    int best = center;
    double highest = -2;
    for (int k = center - radius; k <= center + radius; ++k) {
      auto candidate = input.begin() + k;
      const auto dot =
          std::inner_product(reference, reference + hop, candidate, 0.);
      const auto power =
          std::inner_product(candidate, candidate + hop, candidate, 1.);
      const double lag = double(k - center) / radius;
      const double score = dot / std::sqrt(energy * power) - .04 * lag * lag;
      if (score > highest) {
        highest = score;
        best = k;
      }
    }
    for (int j = 0; j < hop; ++j)
      reference[j] += fade[j] * (input[best + j] - reference[j]);
    std::copy_n(input.begin() + best + hop, hop, reference + hop);
  }
  samples.resize(length);
  std::transform(output.begin(), output.begin() + length, samples.begin(),
                 [](double x) { return qint16(std::nearbyint(x)); });
  return QByteArray(reinterpret_cast<const char*>(samples.data()), length * 2);
}

Result Engine::decode(const QString& model, const QByteArray& pcm, int rate,
                      std::atomic_bool& stop, const Context& context) {
  auto result = decodeOnce(model, pcm, rate, stop, context);
  if (result.segments.size() != 1) return result;
  auto& segment = result.segments.front();
  const auto base =
      caption(segment.raw, segment.interpretation, segment.tokens);
  QStringList slower;
  auto voted = voteNumbers(base, slower);
  for (const double speed : {.95, .90, .85}) {
    if (stop) return {};
    if (voted) break;
    QString other;
    // A window stretched beyond the encoder limit cannot provide a vote.
    if (pcm.size() <= rate * 60 * speed) {
      auto pass = decodeOnce(model, stretchSpeech(pcm, rate, speed), rate, stop,
                             context);
      if (stop) return {};
      if (!pass.error.isEmpty()) return pass;
      ++segment.speedPasses;
      if (pass.segments.size() == 1) {
        const auto& s = pass.segments.front();
        other = caption(s.raw, s.interpretation, s.tokens);
        for (const auto& alternative : s.radioAlternatives)
          if (!segment.radioAlternatives.contains(alternative))
            segment.radioAlternatives.append(alternative);
      }
    }
    slower.append(other);
    voted = voteNumbers(base, slower);
  }
  segment.voted = *voted;
  return result;
}

Result Engine::decodeOnce(const QString& model, const QByteArray& pcm, int rate,
                          std::atomic_bool& stop, const Context& context) {
  if (stop) return {};
  if ((rate != 8000 && rate != 16000) || pcm.size() % 2 ||
      pcm.size() < rate / 2 || pcm.size() > rate * 60)
    return {{}, "Expected 0.25–30 seconds of mono PCM."};
  auto padded = pcm;
  if (padded.size() < rate * 2)
    padded.append(QByteArray(rate * 2 - padded.size(), 0));
  const SDL_AudioSpec src{SDL_AUDIO_S16, 1, rate}, dst{SDL_AUDIO_F32, 1, 16000};
  Uint8* converted = nullptr;
  int length = 0;
  if (!SDL_ConvertAudioSamples(
          &src, reinterpret_cast<const Uint8*>(padded.constData()),
          int(padded.size()), &dst, &converted, &length))
    return {{}, QString::fromUtf8(SDL_GetError())};
  std::unique_ptr<Uint8, decltype(&SDL_free)> owner(converted, SDL_free);
  const auto* samples = reinterpret_cast<const float*>(converted);
  const int count = length / sizeof(float);
  if (!decoder_ || path_ != model) {
    decoder_.reset();
    const QFileInfo file(model);
    const auto projector = file.absolutePath() + "/mmproj-" + file.fileName();
    if (!file.isFile() || !QFileInfo(projector).isFile())
      return {{},
              "Select the Qwen3-ASR GGUF with its matching mmproj- file in the "
              "same folder."};
    static std::once_flag initialized;
    std::call_once(initialized, llama_backend_init);
    auto next = std::make_unique<Decoder>();
    next->model.reset(llama_model_load_from_file(
        QFile::encodeName(model).constData(), llama_model_default_params()));
    if (!next->model) return {{}, "Unable to load Qwen3-ASR model."};
    auto params = llama_context_default_params();
    // Alternate banks of sequence IDs so siblings can share their prefix.
    params.n_ctx = 4096;
    params.n_seq_max = 32;
    params.kv_unified = true;
    params.n_batch = 1024;
    next->language.reset(llama_init_from_model(next->model.get(), params));
    if (!next->language) return {{}, "Unable to initialize llama.cpp."};
    next->audio.reset(
        mtmd_init_from_file(QFile::encodeName(projector).constData(),
                            next->model.get(), mtmd_context_params_default()));
    if (!next->audio || mtmd_get_audio_sample_rate(next->audio.get()) != 16000)
      return {{}, "Unable to load Qwen3-ASR audio projector."};
    decoder_ = std::move(next);
    path_ = model;
  }
  if (stop) return {};
  auto* audio = decoder_->audio.get();
  auto* language = decoder_->language.get();
  llama_memory_clear(llama_get_memory(language), true);
  // mtmd inserts the audio delimiters. Radar data stays outside the prompt.
  const QByteArray prompt =
      QByteArray(
          "<|im_start|>system\nUS air traffic control radio communication in "
          "English.<|im_end|>\n<|im_start|>user\n") +
      mtmd_get_marker(audio) + "<|im_end|>\n<|im_start|>assistant\n";
  const mtmd_input_text input{prompt.constData(), size_t(prompt.size()), false,
                              true};
  std::unique_ptr<mtmd_bitmap, decltype(&mtmd_bitmap_free)> bitmap(
      mtmd_bitmap_init_from_audio(count, samples), mtmd_bitmap_free);
  const auto* media = bitmap.get();
  std::unique_ptr<mtmd_input_chunks, decltype(&mtmd_input_chunks_free)> chunks(
      mtmd_input_chunks_init(), mtmd_input_chunks_free);
  llama_pos past = 0;
  if (!media || !chunks ||
      mtmd_tokenize(audio, chunks.get(), &input, &media, 1) ||
      mtmd_helper_eval_chunks(audio, language, chunks.get(), 0, 0,
                              llama_n_batch(language), true, &past))
    return {{}, "Could not encode radio audio."};

  const auto* vocab = llama_model_get_vocab(decoder_->model.get());
  const int size = llama_vocab_n_tokens(vocab);
  constexpr int kWidth = 10;
  struct Beam : Hypothesis {
    int sequence = 0, row = -1;
    llama_token id = -1;
    bool speaking = false, finished = false;
  };
  auto memory = llama_get_memory(language);
  std::unique_ptr<llama_batch_ext, decltype(&llama_batch_ext_free)> batch(
      llama_batch_ext_init(language), llama_batch_ext_free);
  if (!batch) return {{}, "Unable to initialize the decoder batch."};
  QList<Beam> beams{Beam{}};
  std::vector<int> ids(size);
  const int width = std::min(kWidth, size);
  for (int step = 0; step < 128; ++step) {
    QList<Beam> next;
    for (const auto& beam : beams) {
      if (stop) return {};
      if (beam.finished) {
        next.append(beam);
        continue;
      }
      const auto* logits = llama_get_logits_ith(language, beam.row);
      if (!logits) return {{}, "Missing Qwen3-ASR predictions."};
      const int count = beam.speaking ? width : 1;
      std::iota(ids.begin(), ids.end(), 0);
      std::partial_sort(ids.begin(), ids.begin() + count, ids.end(),
                        [&](int a, int b) { return logits[a] > logits[b]; });
      const float peak = logits[ids.front()];
      double sum = 0;
      for (int j = 0; j < size; ++j) sum += std::exp(logits[j] - peak);
      if (!std::isfinite(sum)) continue;
      for (int i = 0; i < count; ++i) {
        const auto id = ids[i];
        const double lp = logits[id] - peak - std::log(sum);
        Beam child = beam;
        child.id = id;
        child.score += lp;
        child.finished = llama_vocab_is_eog(vocab, id);
        if (!child.finished) {
          QByteArray piece(256, Qt::Uninitialized);
          int n = llama_token_to_piece(vocab, id, piece.data(),
                                       int(piece.size()), 0, true);
          if (n < 0) {
            piece.resize(-n);
            n = llama_token_to_piece(vocab, id, piece.data(), int(piece.size()),
                                     0, true);
          }
          if (n < 0) continue;
          piece.resize(n);
          if (!beam.speaking)
            child.speaking = piece == "<asr_text>";
          else {
            child.text += piece;
            child.tokens.append(
                {id, piece, float(std::exp(lp)), float(lp), -1, -1});
          }
        }
        next.append(std::move(child));
      }
    }
    std::stable_sort(
        next.begin(), next.end(),
        [](const Beam& a, const Beam& b) { return a.rank() > b.rank(); });
    if (next.size() > width) next.resize(width);
    beams = std::move(next);
    llama_batch_ext_clear(batch.get());
    const int bank = step % 2 ? 0 : kWidth;
    int pending = 0;
    for (auto& beam : beams) {
      if (beam.finished) continue;
      const int seq = bank + pending++;
      if (!llama_memory_seq_rm(memory, seq, -1, -1))
        return {{}, "Unable to recycle Qwen3-ASR sequence."};
      llama_memory_seq_cp(memory, beam.sequence, seq, -1, -1);
      beam.sequence = seq;
      beam.row = llama_batch_ext_add_token(batch.get(), seq, beam.id);
      if (beam.row < 0 ||
          !llama_batch_ext_set_pos(batch.get(), beam.row, &past) ||
          !llama_batch_ext_set_output_logits(batch.get(), beam.row, true))
        return {{}, "Unable to prepare Qwen3-ASR beam."};
    }
    if (!pending) break;
    if (llama_process(language, LLAMA_PROCESS_TYPE_DECODE, batch.get()))
      return {{}, "Qwen3-ASR decoding failed."};
    ++past;
  }
  QList<Hypothesis> paths;
  for (const auto& beam : beams)
    if (beam.finished && !beam.text.trimmed().isEmpty()) paths.append(beam);
  if (stop) return {};
  return {{rerank(std::move(paths), context, pcm.size() / (rate / 500))}, {}};
}
}  // namespace stars::stt
