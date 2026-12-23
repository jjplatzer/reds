#pragma once
#include <QString>

class QVBoxLayout;

namespace stars::ui {
class AtcAudio;
class Playback;
void addCommunicationsSearch(QVBoxLayout* layout, const QString& catalogPath);
void addRecordingPanel(QVBoxLayout* layout, AtcAudio& audio,
                       Playback& playback);
}  // namespace stars::ui
