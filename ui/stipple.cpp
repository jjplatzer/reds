#include "stipple.h"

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
constexpr int gutter = 8;
QString channels(std::uint32_t rgb) {
  const auto color = QColor::fromRgb(rgb);
  return QString("%1, %2, %3")
      .arg(color.red())
      .arg(color.green())
      .arg(color.blue());
}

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
  QPoint cell(QPoint p) const {
    return {p.x() * 32 / width(), p.y() * 32 / height()};
  }
  void paintEvent(QPaintEvent*) override {
    QPainter painter(this);
    paint(painter);
  }
  void mousePressEvent(QMouseEvent* e) override {
    if (!edit || !rect().contains(e->pos()) ||
        (e->button() != Qt::LeftButton && e->button() != Qt::RightButton))
      return;
    last_ = cell(e->pos());
    edit(last_, e->button() == Qt::LeftButton);
  }
  void mouseMoveEvent(QMouseEvent* e) override {
    if (!edit || !(e->buttons() & (Qt::LeftButton | Qt::RightButton)) ||
        !rect().contains(e->pos()))
      return;
    const auto to = cell(e->pos());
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
  auto* preset = new QComboBox;
  preset->setObjectName("wxImport");
  preset->addItems({"Copy preset…", "Light", "Dense", "Squares"});
  top->addWidget(preset);
  auto* actions = new QHBoxLayout;
  layout->addLayout(actions);
  auto* body = new QHBoxLayout;
  layout->addLayout(body);
  body->setSpacing(gutter);
  auto* grid = new Grid;
  grid_ = grid;
  grid->setObjectName("wxGrid");
  grid->setMinimumWidth(192);
  grid->setCursor(Qt::CrossCursor);
  grid->paint = [this](QPainter& p) {
    p.fillRect(grid_->rect(), QColor("#383844"));
    for (int y = 0; y < 32; ++y)
      for (int x = 0; x < 32; ++x) {
        const bool on = ink(custom_.masks[slot_], x, y);
        const auto bg =
            (x / 4 + y / 4) % 2 ? QColor("#666678") : QColor("#535363");
        // Round cell edges up to match the inverse hit test at fractional
        // pitches.
        const auto edge = [this](int index) {
          return (index * grid_->width() + 31) / 32;
        };
        p.fillRect(edge(x), edge(y), edge(x + 1) - edge(x) - 1,
                   edge(y + 1) - edge(y) - 1,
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
  body->addWidget(grid, 3);
  rows_ = new QPlainTextEdit;
  rows_->setObjectName("wxRows");
  rows_->setAccessibleName("32 hexadecimal rows, top first");
  rows_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
  rows_->setLineWrapMode(QPlainTextEdit::NoWrap);
  rows_->setMinimumWidth(88);
  rows_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
  rows_->setStyleSheet(
      "background:#17171f;color:white;border:1px solid #686870;");
  body->addWidget(rows_, 1);
  layout->addWidget(new QLabel("Drag to Draw, Right-Click to Delete"));
  for (const auto& name : QStringList{"Invert", "Rotate", "Mirror", "Clear"}) {
    auto* button = new QPushButton(name);
    button->setAutoDefault(false);
    button->setObjectName("wx" + name);
    actions->addWidget(button);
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
  auto* colors = new QGridLayout;
  layout->addLayout(colors);
  const QString c = "(25[0-5]|2[0-4][0-9]|[01]?[0-9]?[0-9])";
  auto* validator = new QRegularExpressionValidator(
      QRegularExpression(QString(R"(\s*%1\s*,\s*%1\s*,\s*%1\s*)").arg(c)),
      this);
  auto field = [&](int row, const QString& title, const QString& name) {
    auto* label = new QLabel(title);
    auto* edit = new QLineEdit;
    edit->setObjectName(name);
    edit->setValidator(validator);
    label->setBuddy(edit);
    colors->addWidget(label, row, 0);
    colors->addWidget(edit, row, 1);
    connect(edit, &QLineEdit::textChanged, this, [this, edit, row] {
      if (edit->hasAcceptableInput()) {
        const auto parts = edit->text().split(',');
        auto& rgb = row == 0 ? custom_.colors[slot_] : custom_.textColor;
        rgb =
            QColor(parts[0].toInt(), parts[1].toInt(), parts[2].toInt()).rgb() &
            0xffffff;
        grid_->update();
        preview_->update();
      }
      validate();
    });
    return edit;
  };
  rgb_ = field(0, "Stipple Color:", "wxRGB");
  textRgb_ = field(1, "Text Color:", "wxTextRGB");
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
  preview->setToolTip(
      "Full brightness preview at one mask bit per display pixel");
  fills_.fill(Qt::darkGray);
  preview->paint = [this](QPainter& p) {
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
    if (!font_) return;
    // The radar uses one bitmap texel per logical pixel at both DPI scales.
    const auto textColor = QColor::fromRgb(custom_.textColor);
    for (int i = 0; i < 6; ++i) {
      const auto* glyph = font_->glyph('1' + i);
      if (!glyph) continue;
      const int x0 =
          ((2 * i + 1) * preview_->width() / 6 - glyph->advance) / 2 +
          glyph->offsetX;
      const int y0 =
          (preview_->height() - int(font_->lineHeight)) / 2 + glyph->offsetY;
      for (unsigned y = 0; y < glyph->height; ++y)
        for (unsigned x = 0; x < glyph->width; ++x)
          if (font_->pixels[(glyph->y + y) * font_->atlasWidth + glyph->x + x])
            p.fillRect(x0 + int(x), y0 + int(y), 1, 1, textColor);
    }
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
  textRgb_->setText(channels(custom_.textColor));
  refresh();
}
void StippleEditor::resizeEvent(QResizeEvent*) {
  // Match the horizontal layout's 3:1 stretch while keeping the grid square.
  const int height = qRound((width() - gutter) * 0.75);
  grid_->setFixedHeight(height);
  rows_->setFixedHeight(height);
}
void StippleEditor::setPreviewFont(const renderer::FontSize* font) {
  font_ = font;
  preview_->update();
}
void StippleEditor::setFill(int i, QColor fill) {
  if (fill.isValid()) {
    fills_.at(i) = fill;
    preview_->update();
  }
}
void StippleEditor::refresh() {
  const QSignalBlocker block(rows_);
  QStringList lines;
  for (int y = 31; y >= 0; --y)
    lines.append(QStringLiteral("%1")
                     .arg(custom_.masks[slot_][y], 8, 16, QLatin1Char('0'))
                     .toUpper());
  rows_->setPlainText(lines.join('\n'));
  rgb_->setText(channels(custom_.colors[slot_]));
  grid_->update();
  preview_->update();
  validate();
}
bool StippleEditor::valid() const {
  StippleMask ignored;
  return textRgb_->hasAcceptableInput() && rgb_->hasAcceptableInput() &&
         parseRows(rows_->toPlainText(), ignored);
}
void StippleEditor::validate() {
  const bool ok = valid();
  slots_->setEnabled(ok);
  grid_->setEnabled(ok);
  error_->setText(
      "Enter 32 rows of 8 hex digits and RGB values from 0 to 255.");
  error_->setVisible(!ok);
  emit validityChanged();
}
}  // namespace stars::ui
