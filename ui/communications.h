#pragma once
#include <QString>

class QVBoxLayout;

namespace stars {
class STARSPane;
}
namespace stars::ui {
class AtcAudio;
class Playback;
void addCommunicationsSearch(QVBoxLayout* layout, const QString& catalogPath);
void addRecordingPanel(QVBoxLayout* layout, AtcAudio& audio, Playback& playback,
                       const STARSPane* scope = nullptr);
}  // namespace stars::ui
