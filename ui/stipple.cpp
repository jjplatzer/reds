#include "stipple.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFontDatabase>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace stars::ui {
namespace {
using renderer::StippleMask;
constexpr int cell = 7;
// The editor presents top row first. The GPU mask has a bottom-left origin.
unsigned bit(int x) { return 1u << (31 - x); }
bool ink(const StippleMask& mask, int x, int y) {
  return mask[31 - y] & bit(x);
}

class Grid : public QWidget {
 public:
  std::function<void(QPainter&)> paint;
  std::function<void(QPoint, bool)> edit;

 private:
  QPoint last_;
  void paintEvent(QPaintEvent*) override {
    QPainter painter(this);
    paint(painter);
  }
  void mousePressEvent(QMouseEvent* e) override {
    if (!edit || !rect().contains(e->pos()) ||
        (e->button() != Qt::LeftButton && e->button() != Qt::RightButton))
      return;
    last_ = QPoint(e->pos().x() / cell, e->pos().y() / cell);
    edit(last_, e->button() == Qt::LeftButton);
  }
  void mouseMoveEvent(QMouseEvent* e) override {
    if (!edit || !(e->buttons() & (Qt::LeftButton | Qt::RightButton)) ||
        !rect().contains(e->pos()))
      return;
    const auto to = QPoint(e->pos().x() / cell, e->pos().y() / cell);
    const auto delta = to - last_;
    const int steps = std::max(std::abs(delta.x()), std::abs(delta.y()));
    for (int i = 1; i <= steps; ++i)
      edit(last_ + delta * (double(i) / steps),
           e->buttons().testFlag(Qt::LeftButton));
    last_ = to;
  }
};

bool parseRows(const QString& text, StippleMask& mask) {
  const auto lines = text.trimmed().split('\n');
  if (lines.size() != 32) return false;
  static const QRegularExpression format("^[0-9A-Fa-f]{8}$");
  for (int i = 0; i < 32; ++i) {
    const auto line = lines[i].trimmed();
    if (!format.match(line).hasMatch()) return false;
    mask[31 - i] = line.toUInt(nullptr, 16);
  }
  return true;
}
}  // namespace

StippleEditor::StippleEditor(const CustomStipple& initial) : custom_(initial) {
  setObjectName("wxEditor");
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 4, 0, 0);
  layout->setSpacing(6);
  auto* top = new QHBoxLayout;
  layout->addLayout(top);
  const QStringList names{"A", "B", "C", "D", "E", "F"};
  slots_ = new QComboBox;
  slots_->setObjectName("wxSlot");
  slots_->addItems(names);
  top->addWidget(new QLabel("Mask"));
  top->addWidget(slots_);
  top->addStretch();
  auto* sample = new QCheckBox("Sample text");
  top->addWidget(sample);
  top->addStretch();
  auto* preset = new QComboBox;
  preset->setObjectName("wxImport");
  preset->addItems({"Copy preset…", "Light", "Dense", "Black squares"});
  top->addWidget(preset);
  auto* body = new QHBoxLayout;
  layout->addLayout(body);
  auto* grid = new Grid;
  grid_ = grid;
  grid->setObjectName("wxGrid");
  grid->setFixedSize(cell * 32, cell * 32);
  grid->setCursor(Qt::CrossCursor);
  grid->paint = [this](QPainter& p) {
    p.fillRect(grid_->rect(), QColor("#383844"));
    for (int y = 0; y < 32; ++y)
      for (int x = 0; x < 32; ++x) {
        const bool on = ink(custom_.masks[slot_], x, y);
        const auto bg =
            (x / 4 + y / 4) % 2 ? QColor("#666678") : QColor("#535363");
        p.fillRect(x * cell, y * cell, cell - 1, cell - 1,
                   on ? QColor::fromRgb(custom_.colors[slot_]) : bg);
      }
  };
  grid->edit = [this](QPoint pos, bool on) {
    auto& row = custom_.masks[slot_][31 - pos.y()];
    const auto before = row;
    if (on)
      row |= bit(pos.x());
    else
      row &= ~bit(pos.x());
    if (before != row) refresh();
  };
  body->addWidget(grid);
  rows_ = new QPlainTextEdit;
  rows_->setObjectName("wxRows");
  rows_->setAccessibleName("32 hexadecimal rows, top first");
  rows_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
  rows_->setLineWrapMode(QPlainTextEdit::NoWrap);
  rows_->setFixedHeight(32 * cell - 60);
  rows_->setMinimumWidth(118);
  rows_->setStyleSheet(
      "background:#17171f;color:white;border:1px solid #686870;");
  auto* side = new QVBoxLayout;
  side->setSpacing(4);
  body->addLayout(side);
  side->addWidget(rows_);
  layout->addWidget(
      new QLabel("Drag to draw · Right-drag to erase · 8 hex digits per row"));
  auto* actions = new QGridLayout;
  side->addLayout(actions);
  for (const auto& name : QStringList{"Invert", "Rotate", "Mirror", "Clear"}) {
    auto* button = new QPushButton(name);
    button->setAutoDefault(false);
    button->setObjectName("wx" + name);
    const int index = actions->count();
    actions->addWidget(button, index / 2, index % 2);
    connect(button, &QPushButton::clicked, this, [this, name] {
      auto& mask = custom_.masks[slot_];
      const auto old = mask;
      mask.fill(0);
      if (name != "Clear")
        for (int y = 0; y < 32; ++y)
          for (int x = 0; x < 32; ++x) {
            if (ink(old, x, y) == (name == "Invert")) continue;
            if (name == "Rotate")
              mask[31 - x] |= bit(31 - y);
            else
              mask[31 - y] |= bit(name == "Mirror" ? 31 - x : x);
          }
      refresh();
    });
  }
  auto* colors = new QHBoxLayout;
  layout->addLayout(colors);
  hex_ = new QLineEdit;
  hex_->setObjectName("wxHex");
  hex_->setValidator(new QRegularExpressionValidator(
      QRegularExpression("#[0-9a-fA-F]{6}"), hex_));
  rgb_ = new QLineEdit;
  rgb_->setObjectName("wxRGB");
  const QString c = "(25[0-5]|2[0-4][0-9]|[01]?[0-9]?[0-9])";
  rgb_->setValidator(new QRegularExpressionValidator(
      QRegularExpression(QString(R"(\s*%1\s*,\s*%1\s*,\s*%1\s*)").arg(c)),
      rgb_));
  for (auto rgb : {0x000000, 0x808080, 0xffffff}) {
    auto* button = new QPushButton;
    button->setFixedSize(20, 20);
    button->setAutoDefault(false);
    const auto value = QColor::fromRgb(rgb);
    button->setAccessibleName("Use " + value.name());
    button->setStyleSheet("background:" + value.name() +
                          ";border:1px solid #878796;border-radius:3px;");
    connect(button, &QPushButton::clicked, this, [this, value] {
      color(value);
      validate();
    });
    colors->addWidget(button);
  }
  colors->addWidget(new QLabel("Hex"));
  colors->addWidget(hex_);
  colors->addWidget(new QLabel("RGB"));
  colors->addWidget(rgb_);
  error_ = new QLabel;
  error_->setObjectName("wxError");
  error_->setWordWrap(true);
  error_->setStyleSheet("color:#ffb6a6;");
  layout->addWidget(error_);
  auto* levels = new QGridLayout;
  layout->addLayout(levels);
  levels->setHorizontalSpacing(3);
  auto* preview = new Grid;
  preview_ = preview;
  preview->setObjectName("wxPreview");
  preview->setFixedHeight(48);
  connect(sample, &QCheckBox::toggled, preview,
          [preview] { preview->update(); });
  preview->setToolTip(
      "Full brightness preview at one mask bit per display pixel");
  fills_.fill(Qt::darkGray);
  preview->paint = [this, sample](QPainter& p) {
    const auto ratio = preview_->devicePixelRatioF();
    QImage image(preview_->size() * ratio, QImage::Format_RGB32);
    for (int y = 0; y < image.height(); ++y) {
      auto* line = reinterpret_cast<QRgb*>(image.scanLine(y));
      for (int x = 0; x < image.width(); ++x) {
        const int i = x * 6 / image.width();
        const auto slot = custom_.levels[i];
        line[x] = slot && ink(custom_.masks[slot - 1], x % 32, y % 32)
                      ? 0xff000000u | custom_.colors[slot - 1]
                      : fills_[i].rgb();
      }
    }
    image.setDevicePixelRatio(ratio);
    p.drawImage(0, 0, image);
    p.setPen(Qt::white);
    if (sample->isChecked())
      p.setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    for (int i = 0; i < 6; ++i)
      p.drawText(i * preview_->width() / 6, 0, preview_->width() / 6,
                 preview_->height(), Qt::AlignCenter,
                 sample->isChecked() ? QString("AAL%1\n120 25").arg(i + 1)
                                     : QString::number(i + 1));
  };
  levels->addWidget(preview, 0, 0, 1, 6);
  for (int i = 0; i < 6; ++i) {
    auto* combo = new QComboBox;
    combo->setObjectName("wxLevel" + QString::number(i + 1));
    combo->setAccessibleName("Weather level " + QString::number(i + 1));
    combo->addItem("Solid");
    combo->addItems(names);
    combo->setCurrentIndex(int(custom_.levels[i]));
    combo->setMinimumContentsLength(1);
    combo->setSizeAdjustPolicy(
        QComboBox::AdjustToMinimumContentsLengthWithIcon);
    levels->addWidget(combo, 1, i);
    levels->setColumnStretch(i, 1);
    connect(combo, &QComboBox::currentIndexChanged, this, [this, i](int slot) {
      custom_.levels[i] = slot;
      preview_->update();
    });
  }
  connect(slots_, &QComboBox::currentIndexChanged, this, [this](int i) {
    slot_ = i;
    refresh();
  });
  connect(preset, &QComboBox::activated, this, [this, preset](int i) {
    if (!i) return;
    custom_.masks[slot_] = i == 1   ? renderer::lightMask
                           : i == 2 ? renderer::denseMask
                                    : renderer::squareMask;
    custom_.colors[slot_] = i == 3 ? 0 : 0xffffff;
    preset->setCurrentIndex(0);
    refresh();
  });
  connect(rows_, &QPlainTextEdit::textChanged, this, [this] {
    StippleMask next;
    if (parseRows(rows_->toPlainText(), next)) {
      custom_.masks[slot_] = next;
      grid_->update();
      preview_->update();
    }
    validate();
  });
  connect(hex_, &QLineEdit::textChanged, this, [this] {
    if (hex_->hasAcceptableInput()) color(QColor(hex_->text()), hex_);
    validate();
  });
  connect(rgb_, &QLineEdit::textChanged, this, [this] {
    if (rgb_->hasAcceptableInput()) {
      const auto values = rgb_->text().split(',');
      color(QColor(values[0].toInt(), values[1].toInt(), values[2].toInt()),
            rgb_);
    }
    validate();
  });
  refresh();
}
void StippleEditor::setFill(int i, QColor fill) {
  if (fill.isValid()) {
    fills_.at(i) = fill;
    preview_->update();
  }
}
void StippleEditor::color(QColor value, QLineEdit* source) {
  custom_.colors[slot_] = value.rgb() & 0xffffff;
  const QSignalBlocker a(hex_), b(rgb_);
  if (source != hex_) hex_->setText(value.name().toUpper());
  if (source != rgb_)
    rgb_->setText(QString("%1, %2, %3")
                      .arg(value.red())
                      .arg(value.green())
                      .arg(value.blue()));
  grid_->update();
  preview_->update();
}
void StippleEditor::refresh() {
  const QSignalBlocker block(rows_);
  QStringList lines;
  for (int y = 31; y >= 0; --y)
    lines.append(QStringLiteral("%1")
                     .arg(custom_.masks[slot_][y], 8, 16, QLatin1Char('0'))
                     .toUpper());
  rows_->setPlainText(lines.join('\n'));
  color(QColor::fromRgb(custom_.colors[slot_]));
  validate();
}
bool StippleEditor::valid() const {
  StippleMask ignored;
  return hex_->hasAcceptableInput() && rgb_->hasAcceptableInput() &&
         parseRows(rows_->toPlainText(), ignored);
}
void StippleEditor::validate() {
  const bool ok = valid();
  slots_->setEnabled(ok);
  grid_->setEnabled(ok);
  error_->setText(
      "Enter 32 rows of 8 hex digits and a valid #RRGGBB or RGB color.");
  error_->setVisible(!ok);
  emit validityChanged();
}
}  // namespace stars::ui
