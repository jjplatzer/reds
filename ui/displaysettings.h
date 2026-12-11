#pragma once
#include <QDialog>
#include <QJsonObject>
#include <functional>

#include "renderer/window.h"

class QCheckBox;
class QDoubleSpinBox;
class QComboBox;
class QLineEdit;
class QLabel;
namespace stars::ui {
class DisplaySettings final : public QDialog {
 public:
  DisplaySettings(SDL_Window* window, renderer::Window& output,
                  std::function<bool(const QJsonObject&)> save);
  void configure(const QJsonObject& settings);
  void edit();
  void refresh();
  void fail(const QString& message);

 private:
  void populate(const QJsonObject& settings);
  bool apply(const QJsonObject& settings);
  void report();
  SDL_Window* window_;
  renderer::Window& output_;
  std::function<bool(const QJsonObject&)> save_;
  QJsonObject saved_;
  QByteArray lastSource_;
  bool lastPreserve_{}, lastFitted_{};
  float lastBlack_{}, lastSpread_{};
  QCheckBox* spread_;
  QDoubleSpinBox* coefficient_;
  QCheckBox* finite_;
  QDoubleSpinBox *contrast_, *ambient_;
  QString detected_, status_, destinationName_;
  QCheckBox *enabled_, *preserve_;
  QComboBox *reference_, *destination_;
  QLineEdit *sourcePath_, *destinationPath_;
  QLabel* info_;
};
}  // namespace stars::ui
