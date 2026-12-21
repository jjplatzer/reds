#pragma once
#include <QColor>
#include <QWidget>

#include "../stars/nexrad.h"

class QComboBox;
class QLineEdit;
class QPlainTextEdit;
class QLabel;

namespace stars::ui {
class StippleEditor : public QWidget {
  Q_OBJECT
 public:
  explicit StippleEditor(const CustomStipple& initial);
  void setFill(int level, QColor color);
  bool valid() const;
  const auto& value() const { return custom_; }

 signals:
  void validityChanged();

 private:
  CustomStipple custom_;
  int slot_{};
  QComboBox* slots_;
  QPlainTextEdit* rows_;
  QLineEdit* hex_;
  QLineEdit* rgb_;
  QLabel* error_;
  QWidget* grid_;
  QWidget* preview_;
  std::array<QColor, 6> fills_;
  void refresh();
  void validate();
  void color(QColor value, QLineEdit* source = nullptr);
};
}  // namespace stars::ui
