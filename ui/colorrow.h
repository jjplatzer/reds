#pragma once
#include <QColor>
#include <QWidget>

class QLineEdit;

namespace stars::ui {
class ColorRow : public QWidget {
 public:
  ColorRow(const QString& title, const QString& name, QColor initial,
           QColor fallback);
  QColor color() const;
  void setColor(QColor value);
  const QString& title() const { return title_; }
  QLineEdit* input() const { return input_; }

 private:
  QString title_;
  QLineEdit* input_;
};
}  // namespace stars::ui
