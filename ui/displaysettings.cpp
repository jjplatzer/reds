#include "displaysettings.h"

#include <SDL3/SDL.h>

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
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
bool fittedReference(const QString& ref) {
  return ref == "barco471fitted" || ref == "barco471constrained";
}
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
  reference_->addItem(tr("Barco ISIS MDP-471 (Original Experimental)"),
                      "barco471");
  reference_->addItem(tr("Barco ISIS MDP-471 (FAA 2008 Fitted)"),
                      "barco471fitted");
  reference_->addItem(tr("Barco ISIS MDP-471 (FAA Constrained)"),
                      "barco471constrained");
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
  auto* model = new QWidget;
  auto* fields = new QFormLayout(model);
  fields->setContentsMargins(0, 0, 0, 0);
  finite_ = new QCheckBox(tr("Simulate LCD Black Level"));
  fields->addRow(finite_);
  contrast_ = new QDoubleSpinBox;
  contrast_->setObjectName("referenceContrast");
  contrast_->setRange(2, 100000);
  contrast_->setSuffix(":1");
  fields->addRow(tr("Reference Contrast"), contrast_);
  auto* black = new QLabel;
  fields->addRow(tr("Nominal Black"), black);
  ambient_ = new QDoubleSpinBox;
  ambient_->setRange(0, 150);
  ambient_->setSuffix(tr(" cd/m²"));
  fields->addRow(tr("Ambient Veiling Luminance"), ambient_);
  auto update = [=, this] {
    model->setVisible(fittedReference(reference_->currentData().toString()));
    contrast_->setEnabled(finite_->isChecked());
    black->setText(
        tr("%1 cd/m² at 150 cd/m² white")
            .arg(finite_->isChecked() ? 150. / contrast_->value() : 0, 0, 'f',
                 3));
  };
  connect(reference_, &QComboBox::currentIndexChanged, this, update);
  connect(contrast_, &QDoubleSpinBox::valueChanged, this, update);
  connect(finite_, &QCheckBox::toggled, this, update);
  auto* note = new QLabel(
      tr("This experimental fit uses published FAA recommendations for green "
         "and mixed colors. The full Barco measurements are unavailable. "
         "The constrained profile favors proximity to Rec.709 as a modeling "
         "preference. Nominal black uses the manufacturer’s contrast "
         "specification."));
  note->setWordWrap(true);
  fields->addRow(note);
  layout->addRow(model);
  update();
  spread_ = new QCheckBox(tr("Barco Optical Spread"));
  spread_->setObjectName("opticalSpread");
  layout->addRow(spread_);
  coefficient_ = new QDoubleSpinBox;
  coefficient_->setObjectName("spreadCoefficient");
  coefficient_->setDecimals(4);
  coefficient_->setRange(0, renderer::maxOpticalSpread);
  coefficient_->setSingleStep(.001);
  coefficient_->setToolTip(
      tr("The experimental coefficient is supported by Nashville, IAD and LCD "
         "close-up photographic fits. A calibrated Barco PSF measurement is "
         "unavailable."));
  layout->addRow(tr("Spread coefficient"), coefficient_);
  connect(spread_, &QCheckBox::toggled, coefficient_, &QWidget::setEnabled);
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
                {"opticalSpread", spread_->isChecked()},
                {"spreadCoefficient", coefficient_->value()},
                {"reference", reference_->currentData().toString()},
                {"referenceProfilePath", sourcePath_->text()},
                {"destination", destination_->currentData().toString()},
                {"destinationProfilePath", destinationPath_->text()},
                {"finiteBlack", finite_->isChecked()},
                {"contrastRatio", contrast_->value()},
                {"ambientLuminance", ambient_->value()},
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
  spread_->setChecked(s["opticalSpread"].toBool());
  coefficient_->setValue(s["spreadCoefficient"].toDouble(.005));
  coefficient_->setEnabled(spread_->isChecked());
  contrast_->setValue(s["contrastRatio"].toDouble(550));
  ambient_->setValue(s["ambientLuminance"].toDouble(0));
  finite_->setChecked(s["finiteBlack"].toBool(true));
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
    const float spread =
        s["opticalSpread"].toBool() ? s["spreadCoefficient"].toDouble(.005) : 0;
    const bool emulate = s["enabled"].toBool();
    if (!emulate) ref = "srgb";
    QByteArray source;
    if (ref == "custom") {
      source = readProfile(s["referenceProfilePath"].toString());
      renderer::displayProfileName(bytes(source),
                                   renderer::ProfileUse::Reference);
    }
    if (!emulate && spread == 0) {
      fail(tr("Emulation disabled"));
      return true;
    }
    if (ref == "barco471")
      source = readProfile(QStringLiteral(":/resources/profiles/barco471.icc"));
    float black = 0;
    const bool fitted = fittedReference(ref);
    if (fitted) {
      source =
          readProfile(QStringLiteral(":/resources/profiles/%1.icc").arg(ref));
      double contrast = s["contrastRatio"].toDouble(550);
      double ambient = s["ambientLuminance"].toDouble(0);
      if (!(contrast >= 2 && contrast <= 100000 && ambient >= 0 &&
            ambient <= 150))
        throw std::runtime_error(
            "Invalid reference contrast or ambient luminance");
      black =
          ((s["finiteBlack"].toBool(true) ? 150. / contrast : 0.) + ambient) /
          (150. + ambient);
    }
    bool preserve = s["preserveWhitePoint"].toBool(true);
    if (!output_.gpu().colorManaged() || source != lastSource_ ||
        preserve != lastPreserve_ || black != lastBlack_ ||
        fitted != lastFitted_ || spread != lastSpread_) {
      output_.setColorLut(renderer::makeColorLut(bytes(source), {}, preserve,
                                                 black, fitted, spread));
      lastSpread_ = spread;
      lastFitted_ = fitted;
      lastBlack_ = black;
      lastSource_ = source;
      lastPreserve_ = preserve;
    }
    status_ = emulate ? tr("Reference display emulation active")
                      : tr("Optical spread active");
    report();
    return true;
  } catch (const std::exception& e) {
    status_ = QString::fromUtf8(e.what());
    report();
    return false;
  }
}
}  // namespace stars::ui
