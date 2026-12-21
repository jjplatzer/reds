#include "colorrow.h"

#include <QColorDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>

namespace stars::ui {
namespace {
QString channels(QColor color) {
  return QStringLiteral("%1, %2, %3")
      .arg(color.red())
      .arg(color.green())
      .arg(color.blue());
}

class Swatch final : public QPushButton {
 public:
  QColor value;

 private:
  void paintEvent(QPaintEvent*) override {
    QPainter painter(this);
    painter.fillRect(rect(), value.isValid() ? value : Qt::white);
    if (!value.isValid()) {
      painter.setRenderHint(QPainter::Antialiasing);
      painter.setPen(QPen(Qt::red, 2));
      painter.drawLine(0, height(), width(), 0);
    }
    const bool highlight = hasFocus() || underMouse();
    painter.setPen(QPen(highlight ? QColor("#F0F0F0") : QColor("#727280"),
                        highlight ? 2 : 1));
    painter.drawRect(rect().adjusted(0, 0, -1, -1));
  }
};
}  // namespace

ColorRow::ColorRow(const QString& title, const QString& name, QColor initial,
                   QColor fallback)
    : title_(title), input_(new QLineEdit(channels(initial), this)) {
  auto* layout = new QHBoxLayout(this);
  layout->setContentsMargins(0, 0, 14, 0);
  layout->setSpacing(8);
  auto* label = new QLabel(title);
  label->setBuddy(input_);
  auto* swatch = new Swatch;
  swatch->setObjectName(name + "Swatch");
  swatch->setFixedSize(36, 25);
  swatch->setAutoDefault(false);
  swatch->setAccessibleName("Choose " + title);
  swatch->setToolTip(swatch->accessibleName());
  swatch->value = initial;
  input_->setObjectName(name);
  input_->setAccessibleName(title + " RGB");
  input_->setToolTip("Red, green, blue (0–255 each). Default: " +
                     channels(fallback));
  input_->setFixedWidth(114);
  input_->setMinimumHeight(25);
  layout->addWidget(label, 1);
  layout->addWidget(swatch);
  layout->addWidget(input_);
  connect(input_, &QLineEdit::textChanged, this, [this, swatch] {
    swatch->value = color();
    swatch->update();
  });
  connect(swatch, &QPushButton::clicked, this, [this, fallback] {
    auto current = color();
    const auto picked = QColorDialog::getColor(
        current.isValid() ? current : fallback, window(), title_);
    if (picked.isValid()) setColor(picked);
  });
}

QColor ColorRow::color() const {
  // Validate the completed triplet without blocking intermediate keystrokes.
  static const QRegularExpression rgb(
      R"(^\s*([0-9]{1,3})\s*,\s*([0-9]{1,3})\s*,\s*([0-9]{1,3})\s*$)");
  const auto match = rgb.match(input_->text());
  if (!match.hasMatch()) return {};
  const int r = match.capturedView(1).toInt(),
            g = match.capturedView(2).toInt(),
            b = match.capturedView(3).toInt();
  if (r > 255 || g > 255 || b > 255) return {};
  return QColor(r, g, b);
}
void ColorRow::setColor(QColor value) { input_->setText(channels(value)); }
}  // namespace stars::ui
