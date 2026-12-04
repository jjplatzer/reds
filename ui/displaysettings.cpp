#include "displaysettings.h"

#include <SDL3/SDL.h>

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>
#include <stdexcept>

namespace stars::ui {
namespace {
renderer::ProfileBytes bytes(const QByteArray& data) {
  return {reinterpret_cast<const uint8_t*>(data.constData()),
          size_t(data.size())};
}
QByteArray readProfile(const QString& path) {
  QFile in(path);
  if (!in.open(QIODevice::ReadOnly))
    throw std::runtime_error("Cannot open the selected ICC file");
  auto data = in.read(renderer::maxProfileBytes + 1);
  if (data.isEmpty() || !in.atEnd())
    throw std::runtime_error("Empty or oversized ICC file");
  return data;
}
}  // namespace
DisplaySettings::DisplaySettings(SDL_Window* window, renderer::Window& output,
                                 std::function<bool(const QJsonObject&)> save)
    : window_(window), output_(output), save_(std::move(save)) {
  setWindowTitle(tr("Display Settings"));
  auto* layout = new QFormLayout(this);
  enabled_ = new QCheckBox(tr("Enable Reference Display Emulation"));
  layout->addRow(enabled_);
  reference_ = new QComboBox;
  reference_->addItem(tr("Barco ISIS MDP-471 (Experimental)"), "barco471");
  reference_->addItem(tr("Standard sRGB"), "srgb");
  reference_->addItem(tr("Custom RGB ICC Profile"), "custom");
  layout->addRow(tr("Reference Display"), reference_);
  auto addFile = [&](QComboBox* choice, QString key) {
    auto* row = new QHBoxLayout;
    auto* path = new QLineEdit;
    auto* browse = new QPushButton(tr("Browse…"));
    row->addWidget(path);
    row->addWidget(browse);
    layout->addRow(row);
    auto sync = [=] {
      bool custom = choice->currentData() == key;
      path->setEnabled(custom);
      browse->setEnabled(custom);
    };
    connect(choice, &QComboBox::currentIndexChanged, this, sync);
    sync();
    connect(browse, &QPushButton::clicked, this, [this, path] {
      auto selected = QFileDialog::getOpenFileName(
          this, tr("Select Display Profile"), path->text(),
          tr("ICC Profiles (*.icc *.icm *.ICC *.ICM)"));
      if (!selected.isEmpty()) path->setText(selected);
    });
    return path;
  };
  sourcePath_ = addFile(reference_, "custom");
  destination_ = new QComboBox;
  destination_->addItem(tr("Automatically Detect Current Display"), "auto");
  destination_->addItem(tr("Select Local ICC Profile"), "custom");
  destination_->addItem(tr("Use sRGB Fallback"), "srgb");
  layout->addRow(tr("Destination Display"), destination_);
  destinationPath_ = addFile(destination_, "custom");
  preserve_ = new QCheckBox(tr("Preserve Reference Display White Point"));
  layout->addRow(preserve_);
  auto* note = new QLabel(
      tr("The experimental Barco profile assumes Rec.709 primaries and gamma "
         "2.2. These have not been independently measured."));
  note->setWordWrap(true);
  layout->addRow(note);
  info_ = new QLabel;
  info_->setWordWrap(true);
  info_->setTextFormat(Qt::PlainText);
  layout->addRow(info_);
  auto* buttons =
      new QDialogButtonBox(QDialogButtonBox::Apply | QDialogButtonBox::Cancel |
                           QDialogButtonBox::RestoreDefaults);
  auto* refreshButton = buttons->addButton(tr("Refresh Display Profile"),
                                           QDialogButtonBox::ActionRole);
  connect(refreshButton, &QPushButton::clicked, this, [this] {
    refresh();
    configure(saved_);
  });
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  connect(buttons->button(QDialogButtonBox::RestoreDefaults),
          &QPushButton::clicked, this, [this] { populate({}); });
  connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this,
          [this] {
            QJsonObject next{
                {"enabled", enabled_->isChecked()},
                {"reference", reference_->currentData().toString()},
                {"referenceProfilePath", sourcePath_->text()},
                {"destination", destination_->currentData().toString()},
                {"destinationProfilePath", destinationPath_->text()},
                {"preserveWhitePoint", preserve_->isChecked()}};
            if (apply(next)) {
              if (save_(next)) {
                saved_ = next;
                accept();
              } else
                apply(saved_);
            }
          });
  layout->addRow(buttons);
  resize(510, sizeHint().height());
  refresh();
}
void DisplaySettings::populate(const QJsonObject& s) {
  enabled_->setChecked(s["enabled"].toBool());
  preserve_->setChecked(s["preserveWhitePoint"].toBool(true));
  reference_->setCurrentIndex(
      std::max(0, reference_->findData(s["reference"].toString("barco471"))));
  destination_->setCurrentIndex(
      std::max(0, destination_->findData(s["destination"].toString("auto"))));
  sourcePath_->setText(s["referenceProfilePath"].toString());
  destinationPath_->setText(s["destinationProfilePath"].toString());
}
void DisplaySettings::configure(const QJsonObject& s) {
  saved_ = s;
  if (!apply(s)) fail(status_);
}
void DisplaySettings::edit() {
  populate(saved_);
  report();
  show();
  raise();
  activateWindow();
}
void DisplaySettings::refresh() {
  size_t len{};
  std::unique_ptr<void, decltype(&SDL_free)> icc(
      SDL_GetWindowICCProfile(window_, &len), SDL_free);
  try {
    if (!icc || !len || len > renderer::maxProfileBytes)
      throw std::runtime_error("Profile unavailable or oversized");
    detected_ = QString::fromStdString(renderer::displayProfileName(
        {static_cast<const uint8_t*>(icc.get()), len}));
  } catch (const std::exception& e) {
    detected_ = tr("sRGB fallback (%1)").arg(QString::fromUtf8(e.what()));
  }
  // The effective output profile remains sRGB when the window moves. Only
  // refresh monitor metadata here; manual refresh also reloads custom files.
  if (saved_["destination"].toString("auto") == "auto")
    destinationName_ = detected_;
  report();
}
void DisplaySettings::report() {
  info_->setText(tr("Display: %1\nDetected ICC: %2\nDestination: "
                    "%3\nPresentation: sRGB SDR\n%4\n%5")
                     .arg(QString::fromUtf8(SDL_GetDisplayName(
                              SDL_GetDisplayForWindow(window_))),
                          detected_, destinationName_,
#ifdef Q_OS_MACOS
                          tr("ColorSync handles the final display conversion. "
                             "A manual profile is informational."),
#else
                          tr("Final display conversion depends on the "
                             "compositor. Manual device RGB output is "
                             "unavailable on this sRGB surface."),
#endif
                          status_));
}
void DisplaySettings::fail(const QString& message) {
  output_.gpu().clearColorLut();
  lastSource_.clear();
  status_ = message;
  report();
}
bool DisplaySettings::apply(const QJsonObject& s) {
  try {
    auto dest = s["destination"].toString("auto");
    destinationName_ =
        dest == "auto" ? detected_
        : dest == "srgb"
            ? QStringLiteral("sRGB")
            : QString::fromStdString(renderer::displayProfileName(
                  bytes(readProfile(s["destinationProfilePath"].toString()))));
    auto ref = s["reference"].toString("barco471");
    QByteArray source;
    if (ref == "custom") {
      source = readProfile(s["referenceProfilePath"].toString());
      renderer::displayProfileName(bytes(source),
                                   renderer::ProfileUse::Reference);
    }
    if (!s["enabled"].toBool()) {
      fail(tr("Emulation disabled"));
      return true;
    }
    if (ref == "barco471")
      source = readProfile(QStringLiteral(":/resources/profiles/barco471.icc"));
    bool preserve = s["preserveWhitePoint"].toBool(true);
    if (!output_.gpu().colorManaged() || source != lastSource_ ||
        preserve != lastPreserve_) {
      output_.setColorLut(renderer::makeColorLut(bytes(source), {}, preserve));
      lastSource_ = source;
      lastPreserve_ = preserve;
    }
    status_ = tr("Reference display emulation active");
    report();
    return true;
  } catch (const std::exception& e) {
    status_ = QString::fromUtf8(e.what());
    report();
    return false;
  }
}
}  // namespace stars::ui
