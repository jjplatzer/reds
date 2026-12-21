#pragma once
#include <QColor>
#include <QWidget>

#include "../renderer/font.h"
#include "../stars/nexrad.h"

class QComboBox;
class QPlainTextEdit;
class QLabel;

namespace stars::ui {
class ColorRow;
class StippleEditor : public QWidget {
  Q_OBJECT
 public:
  explicit StippleEditor(const CustomStipple& initial);
  void setPreviewFont(const renderer::FontSize* font);
  void setFill(int level, QColor color);
  bool valid() const;
  ColorRow* invalidColor() const;
  const auto& value() const { return custom_; }

 signals:
  void validityChanged();

 private:
  CustomStipple custom_;
  int slot_{};
  QComboBox* slots_;
  QPlainTextEdit* rows_;
  ColorRow* textRgb_;
  const renderer::FontSize* font_{};
  ColorRow* rgb_;
  QLabel* error_;
  QWidget* grid_;
  QWidget* preview_;
  std::array<QColor, 6> fills_;
  void refresh();
  void validate();
  void resizeEvent(QResizeEvent*) override;
};
}  // namespace stars::ui
