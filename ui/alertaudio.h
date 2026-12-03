#pragma once
#include <SDL3/SDL.h>

#include <QByteArray>

class AlertAudio {
 public:
  explicit AlertAudio(const char* resource = ":/resources/audio/msaw.wav")
      : resource_(resource) {}
  AlertAudio(const AlertAudio&) = delete;
  AlertAudio& operator=(const AlertAudio&) = delete;
  ~AlertAudio();
  void update(bool wanted, int volume);
  bool playing() const { return alarmPlaying; }

 private:
  const char* resource_;
  bool open();
  SDL_AudioStream* alarmStream{};
  QByteArray alarmSample;
  bool alarmInitialized = false, alarmFailed = false, alarmPlaying = false;
};
