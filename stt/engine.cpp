#include "engine.h"

#include <SDL3/SDL.h>
#include <llama.h>
#include <mtmd-helper.h>

#include <QFile>
#include <QFileInfo>
#include <algorithm>
#include <cmath>
#include <mutex>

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

Result Engine::decode(const QString& model, const QByteArray& pcm, int rate,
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
    params.n_ctx = 2048;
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
  Segment segment{0, pcm.size() / (rate / 500), {}, {}, 0, {}, {}, {}};
  QByteArray text;
  std::unique_ptr<llama_batch_ext, decltype(&llama_batch_ext_free)> batch(
      llama_batch_ext_init(language), llama_batch_ext_free);
  if (!batch) return {{}, "Unable to initialize the decoder batch."};
  auto push = [&](llama_token id) {
    llama_batch_ext_clear(batch.get());
    const int index = llama_batch_ext_add_token(batch.get(), 0, id);
    return index >= 0 && llama_batch_ext_set_pos(batch.get(), index, &past) &&
           llama_batch_ext_set_output_logits(batch.get(), index, true) &&
           llama_process(language, LLAMA_PROCESS_TYPE_DECODE, batch.get()) == 0;
  };
  // At an uncertain clearance cue, retain the first token of a plausible
  // approach type. Finish it against the original audio after greedy decode.
  // The next window clears the KV cache, so no second context is needed.
  llama_pos forkPosition = -1;
  llama_token candidate = -1;
  auto alternative = [&]() -> QString {
    if (forkPosition < 0 || text.toLower().count("cleared") != 1 ||
        !llama_memory_seq_rm(llama_get_memory(language), 0, forkPosition, -1))
      return {};
    past = forkPosition;
    QByteArray word;
    auto id = candidate;
    for (int step = 0; step < 5 && !stop; ++step) {
      char bytes[64];
      const int n =
          llama_token_to_piece(vocab, id, bytes, sizeof(bytes), 0, false);
      if (n <= 0) return {};
      for (int j = 0; j < n; ++j) {
        const auto c = bytes[j];
        if (c == ' ' && word.isEmpty()) continue;
        if (c == ' ' || c == ',') return QString::fromLatin1(word).toUpper();
        if (!QChar::fromLatin1(c).isLetter()) return {};
        word += c;
      }
      if (!push(id)) return {};
      ++past;
      const auto* logits = llama_get_logits_ith(language, -1);
      if (!logits) return {};
      id = static_cast<llama_token>(std::max_element(logits, logits + size) -
                                    logits);
    }
    return {};
  };
  bool transcript = false;
  for (int i = 0; i < 128; ++i) {
    if (stop) return {};
    const auto* logits = llama_get_logits_ith(language, -1);
    if (!logits) return {{}, "Missing Qwen3-ASR predictions."};
    const auto* best = std::max_element(logits, logits + size);
    auto id = static_cast<llama_token>(best - logits);
    if (llama_vocab_is_eog(vocab, id)) {
      if (transcript && !text.trimmed().isEmpty()) {
        segment.raw = QString::fromUtf8(text);
        segment.text = segment.raw.simplified();
        segment.interpretation =
            interpret(segment.raw, context, segment.tokens);
        segment.approachAlternative = alternative();
        return {{std::move(segment)}, {}};
      }
      break;
    }
    QByteArray piece(256, Qt::Uninitialized);
    int n = llama_token_to_piece(vocab, id, piece.data(), int(piece.size()), 0,
                                 true);
    if (n < 0) {
      piece.resize(-n);
      n = llama_token_to_piece(vocab, id, piece.data(), int(piece.size()), 0,
                               true);
      if (n < 0) break;
    }
    piece.resize(n);
    if (piece == "<asr_text>") {
      transcript = true;
    } else if (transcript) {
      double sum = 0;
      for (int j = 0; j < size; ++j) sum += std::exp(logits[j] - *best);
      if (!std::isfinite(sum)) break;
      if (!context.routes.isEmpty() && sum >= 1.5 &&
          text.toLower().endsWith("cleared")) {
        // Require an acoustic gap of at most 2.5 natural log units.
        for (const QByteArray& type :
             {QByteArray(" ILS"), QByteArray(" RNAV"), QByteArray(" LOC"),
              QByteArray(" VOR"), QByteArray(" GPS")}) {
          llama_token ids[8];
          if (llama_tokenize(vocab, type.constData(), int(type.size()), ids, 8,
                             false, false) <= 0 ||
              ids[0] == id || *best - logits[ids[0]] > 2.5f)
            continue;
          if (candidate < 0 || logits[ids[0]] > logits[candidate]) {
            candidate = ids[0];
            forkPosition = past;
          }
        }
      }
      text += piece;
      segment.tokens.append(
          {id, piece, float(1 / sum), float(-std::log(sum)), -1, -1});
    }
    if (!push(id)) return {{}, "Qwen3-ASR decoding failed."};
    ++past;
  }
  // Withhold empty or truncated generations.
  segment.tokens.clear();
  segment.text = segment.raw = "[unintelligible]";
  return {{std::move(segment)}, {}};
}
}  // namespace stars::stt
