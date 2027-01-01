#include "adaptation.h"

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFrame>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QVBoxLayout>
#include <algorithm>
#include <limits>

#include "colorrow.h"
#include "scrollbar.h"
#include "stipple.h"
#include "theme.h"

namespace stars::ui {
namespace {
QVBoxLayout* section(QVBoxLayout* parent, const QString& title) {
  auto* container = new QWidget;
  auto* layout = new QVBoxLayout(container);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(parent->spacing());
  parent->addWidget(container);
  auto* heading = new QLabel(title);
  auto font = interBlackFont();
  font.setPixelSize(13);
  heading->setFont(font);
  heading->setStyleSheet(
      QStringLiteral("font-family: '%1'; font-size: 13px; font-weight: 900;")
          .arg(font.family()));
  heading->setAlignment(Qt::AlignCenter);
  layout->addWidget(heading);
  auto* rule = new QFrame;
  rule->setFixedHeight(1);
  rule->setStyleSheet("background-color: rgba(255,255,255,102);");
  layout->addWidget(rule);
  return layout;
}
template <typename Choice>
QWidget* selectorSection(QVBoxLayout* parent, const QString& title,
                         const QString& prefix, const QStringList& names,
                         Choice& selected,
                         const std::function<void(Choice)>& change) {
  auto* layout = section(parent, title);
  layout->setContentsMargins(0, 8, 0, 0);
  auto* selector = new QWidget;
  auto* segments = new QGridLayout(selector);
  segments->setContentsMargins(0, 0, 0, 0);
  segments->setSpacing(0);
  auto* group = new QButtonGroup(selector);
  for (int i = 0; i < names.size(); ++i) {
    auto* button = new QPushButton(names[i], selector);
    button->setObjectName(prefix + names[i]);
    button->setAccessibleName(title + " " + names[i]);
    button->setProperty("segment", i % 2 == 0 ? "first" : "last");
    button->setAutoDefault(false);
    button->setCheckable(true);
    group->addButton(button, i);
    segments->addWidget(button, i / 2, i % 2);
  }
  group->button(static_cast<int>(selected))->setChecked(true);
  layout->addWidget(selector, 0, Qt::AlignHCenter);
  QObject::connect(
      group, &QButtonGroup::idClicked, selector,
      [&selected, &change, group, selector, title](int id) {
        const auto value = static_cast<Choice>(id);
        if (value == selected) return;
        try {
          if (change) change(value);
          selected = value;
        } catch (const std::exception& error) {
          group->button(static_cast<int>(selected))->setChecked(true);
          QMessageBox::warning(selector, "Could Not Change " + title,
                               QString::fromUtf8(error.what()));
        }
      });
  return layout->parentWidget();
}

}  // namespace

Adaptation::Adaptation() = default;
Adaptation::~Adaptation() = default;
void Adaptation::configure(QList<PaletteColor> defaults,
                           ColorOverrides overrides, SaveColors save) {
  defaults_ = std::move(defaults);
  overrides_ = std::move(overrides);
  save_ = std::move(save);
}
void Adaptation::configureSymbols(
    QStringList codes, QStringList selected,
    std::function<void(const QStringList&)> save) {
  codes_ = std::move(codes);
  subsetSymbols_ = std::move(selected);
  saveSymbols_ = std::move(save);
}
void Adaptation::configureStipple(WxStipple mode,
                                  std::function<void(WxStipple)> change) {
  stipple_ = mode;
  changeStipple_ = std::move(change);
}
void Adaptation::configureFont(bool setB, std::function<void(bool)> change) {
  setB_ = setB;
  changeFont_ = std::move(change);
}
void Adaptation::setPreviewFont(const renderer::FontSize& font) {
  if (previewFont_ == &font) return;
  previewFont_ = &font;
  if (!dialog_) return;
  if (auto* editor = dialog_->findChild<StippleEditor*>())
    editor->setPreviewFont(previewFont_);
}
void Adaptation::open() {
  if (dialog_ && dialog_->isVisible()) {
    dialog_->raise();
    dialog_->activateWindow();
    return;
  }
  dialog_ = std::make_unique<QDialog>();
  auto* dialog = dialog_.get();
  dialog->setWindowTitle("Adaptation Settings");
  dialog->setObjectName("adaptationSettings");
  auto* layout = new QVBoxLayout(dialog);
  auto* search =
      addDialogSearch(layout, "adaptationSearch", "Search Adaptation Settings");
  const QString paletteTitle = "Color Palette";
  auto* scroll = new QScrollArea(dialog);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  auto* content = new QWidget;
  auto* sections = new QVBoxLayout(content);
  sections->setContentsMargins(0, 0, 12, 0);
  sections->setSpacing(6);
  sections->setSizeConstraint(QLayout::SetMinAndMaxSize);
  scroll->setWidget(content);
  installOverlayScrollbar(scroll);
  layout->addWidget(scroll, 1);
  auto* palette = section(sections, paletteTitle);
  auto* rows = new QVBoxLayout;
  rows->setContentsMargins(0, 4, 0, 4);
  rows->setSpacing(4);
  QMap<QString, ColorRow*> fields;
  for (const auto& role : defaults_) {
    auto* row = new ColorRow(
        role.label,
        role.key == "BackgroundCeiling" ? "bkcCeiling" : "rgb" + role.key,
        overrides_.value(role.key, role.color), role.color);
    fields.insert(role.key, row);
    rows->addWidget(row);
  }
  palette->addLayout(rows);
  auto* stipple = selectorSection(
      sections, "WX Stipple", "wxStipple",
      {"Standard", "FAA-HF-STD-010A", "HF-STD-010 (Experimental)", "Custom"},
      stipple_, changeStipple_);
  auto* custom = new StippleEditor(custom_);
  custom->setPreviewFont(previewFont_);
  stipple->layout()->addWidget(custom);
  auto* chooseCustom = stipple->findChild<QPushButton*>("wxStippleCustom");
  custom->setVisible(chooseCustom->isChecked());
  QObject::connect(chooseCustom, &QPushButton::toggled, custom,
                   &QWidget::setVisible);
  for (int i = 0; i < 6; ++i) {
    auto* field = fields.value("WX" + QString::number(i + 1));
    if (!field) continue;
    custom->setFill(i, field->color());
    QObject::connect(
        field->input(), &QLineEdit::textChanged, custom,
        [custom, i, field] { custom->setFill(i, field->color()); });
  }
  auto* font = selectorSection(sections, "Font Set", "fontSet", {"A", "B"},
                               setB_, changeFont_);
  auto* alerts = section(sections, "Alerts");
  auto* alertRow = new QHBoxLayout;
  auto* alertLabel = new QLabel("CA Prediction Lookahead");
  auto* seconds = new QSpinBox;
  seconds->setObjectName("caLookaheadSeconds");
  seconds->setAccessibleName("CA Prediction Lookahead");
  seconds->setRange(0, std::numeric_limits<int>::max());
  seconds->setSuffix(" s");
  seconds->setValue(caLookahead_);
  alertLabel->setBuddy(seconds);
  alertRow->addWidget(alertLabel);
  alertRow->addStretch();
  alertRow->addWidget(seconds);
  alerts->addLayout(alertRow);
  auto* durationRow = new QHBoxLayout;
  auto* durationLabel = new QLabel("Alert Sound Duration");
  auto* duration = new QSpinBox;
  duration->setObjectName("alertDurationSeconds");
  duration->setAccessibleName("Alert Sound Duration");
  duration->setRange(0, std::numeric_limits<int>::max());
  duration->setSuffix(" s");
  duration->setValue(alertDuration_);
  durationLabel->setBuddy(duration);
  durationRow->addWidget(durationLabel);
  durationRow->addStretch();
  durationRow->addWidget(duration);
  alerts->addLayout(durationRow);
  auto* codeRow = new QHBoxLayout;
  auto* codeLabel = new QLabel("Default MCI Suppression Code");
  auto* defaultCode = new QLineEdit(mciDefaultCode_);
  defaultCode->setObjectName("mciDefaultCode");
  defaultCode->setAccessibleName(codeLabel->text());
  defaultCode->setValidator(new QRegularExpressionValidator(
      QRegularExpression("[0-7]{4}"), defaultCode));
  defaultCode->setFixedWidth(85);
  codeLabel->setBuddy(defaultCode);
  codeRow->addWidget(codeLabel);
  codeRow->addStretch();
  codeRow->addWidget(defaultCode);
  alerts->addLayout(codeRow);
  auto* qualification = section(sections, "ATPA Qualification");
  auto* volumeRows = new QWidget;
  auto* volumeGrid = new QGridLayout(volumeRows);
  volumeGrid->setColumnStretch(0, 1);
  QMap<QString, QLineEdit*> directionFields;
  const QString direction = "(?:N[EW]?|S[EW]?|E|W)";
  auto* directionValidator = new QRegularExpressionValidator(
      QRegularExpression(QString("(?:%1(?:,%1)*)?").arg(direction)), dialog);
  for (const auto& id : volumes_) {
    auto* field = new QLineEdit(directions_.value(id).toString());
    field->setObjectName("ldrDir" + id);
    field->setValidator(directionValidator);
    field->setAccessibleName(id + " LDR DIR");
    field->setToolTip(
        "Allowed assigned leader directions, e.g. N,NE,E. Empty allows all "
        "directions.");
    field->setFixedWidth(150);
    const int row = directionFields.size();
    volumeGrid->addWidget(new QLabel(id), row, 0);
    volumeGrid->addWidget(field, row, 1);
    directionFields.insert(id, field);
  }
  qualification->addWidget(volumeRows);
  qualification->parentWidget()->setVisible(!directionFields.isEmpty());
  auto* beacons = section(sections, "Adapted Beacon Codes");
  auto* vfr = new QCheckBox("Use V for VFR Squawk 1200");
  vfr->setObjectName("vfrSymbol");
  vfr->setChecked(vfrSymbol_);
  vfr->setToolTip("Use V for 1200 unless a selected custom mapping applies.");
  beacons->addWidget(vfr, 0, Qt::AlignHCenter);
  auto* mappings = new QVBoxLayout;
  beacons->addLayout(mappings);
  const auto addMapping = [mappings](QString code, QString symbol) {
    auto* row = new QWidget;
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* key = new QLineEdit(code);
    key->setObjectName("beaconCode");
    key->setAccessibleName("Beacon Code");
    key->setPlaceholderText("Code or Bank");
    key->setToolTip(
        "Example: 4321 or 43**. Select the code or bank with MULTI FUNC B.");
    key->setMaxLength(4);
    key->setValidator(new QRegularExpressionValidator(
        QRegularExpression("[0-7]{2}(?:[0-7]{2}|[*]{2})"), key));
    auto* value = new QLineEdit(symbol);
    value->setObjectName("beaconSymbol");
    value->setAccessibleName("Position Symbol");
    value->setPlaceholderText("Symbol");
    value->setMaxLength(1);
    value->setValidator(new QRegularExpressionValidator(
        QRegularExpression("[A-Za-z0-9=#$%&?]"), value));
    auto* remove = new QPushButton("Remove");
    remove->setAutoDefault(false);
    layout->addWidget(key);
    layout->addWidget(value);
    layout->addWidget(remove);
    mappings->addWidget(row);
    QObject::connect(remove, &QPushButton::clicked, row, [mappings, row] {
      mappings->removeWidget(row);
      row->hide();
      row->deleteLater();
    });
    return key;
  };
  for (auto it = beaconSymbols_.begin(); it != beaconSymbols_.end(); ++it)
    addMapping(it.key(), it.value().toString());
  auto* addCode = new QPushButton("Add Beacon Code");
  addCode->setObjectName("addBeaconCode");
  addCode->setAutoDefault(false);
  beacons->addWidget(addCode, 0, Qt::AlignHCenter);
  QObject::connect(addCode, &QPushButton::clicked, dialog,
                   [addMapping] { addMapping({}, {})->setFocus(); });
  auto* symbols = section(sections, "Position Symbols");
  auto* subset = new QLabel("Include Controller Subset");
  subset->setAlignment(Qt::AlignCenter);
  symbols->addWidget(subset);
  auto* positionGrid = new QGridLayout;
  symbols->addLayout(positionGrid);
  constexpr int columns = 4;
  for (int i = 0; i < columns; ++i) positionGrid->setColumnStretch(i, 1);
  QList<QCheckBox*> positions;
  for (const auto& code : codes_) {
    auto* box = new QCheckBox(code);
    box->setObjectName("subset" + code);
    box->setLayoutDirection(Qt::RightToLeft);
    box->setChecked(subsetSymbols_.contains(code));
    const int i = positions.size();
    positionGrid->addWidget(box, i / columns, i % columns, Qt::AlignCenter);
    positions.append(box);
  }
  symbols->parentWidget()->setVisible(!positions.isEmpty());
  auto* flightLists = section(sections, "Flight Data Lists");
  auto* coordination = new QWidget;
  auto* options = new QGridLayout(coordination);
  options->setContentsMargins(0, 0, 0, 0);
  auto* infer = new QCheckBox(
      "Infer pending departures for Flight Plan and Coordination lists");
  infer->setObjectName("inferDepartures");
  infer->setToolTip(
      "Flight plans use surface identification and the first recorded radar "
      "owner. "
      "Coordination timing is estimated from radar acquisition. "
      "Acknowledgements are local to "
      "playback.");
  infer->setChecked(
      coordinationSettings_.value("inferDepartures").toBool(true));
  options->addWidget(infer, 0, 0, 1, 2);
  auto* titleTime = new QSpinBox;
  titleTime->setObjectName("coordinationTitleSeconds");
  titleTime->setRange(1, 600);
  titleTime->setValue(coordinationSettings_.value("titleSeconds").toInt(30));
  titleTime->setSuffix(" s");
  auto* titleLabel = new QLabel("Empty list title duration");
  titleLabel->setBuddy(titleTime);
  options->addWidget(titleLabel, 1, 0);
  options->addWidget(titleTime, 1, 1);
  QMap<QString, QCheckBox*> autoBoxes;
  const auto overrides =
      coordinationSettings_.value("autoAcknowledge").toObject();
  QString coordinationSearch =
      "Flight Data Lists Flight Plan Coordination List Infer pending "
      "departures radar "
      "acquisition "
      "Empty list title duration Auto-acknowledge";
  for (auto it = coordinationDefaults_.constBegin();
       it != coordinationDefaults_.constEnd(); ++it) {
    const auto channel = it.value().toObject();
    const auto automatic = channel["autoAcknowledge"].toBool();
    auto label = channel["title"].toString();
    if (!label.startsWith(it.key())) label = it.key() + " " + label;
    auto* box = new QCheckBox("Auto-acknowledge " + label);
    box->setObjectName("coordinationAuto_" + it.key());
    box->setChecked(overrides[it.key()].toBool(automatic));
    box->setToolTip(QString("CRC default: %1. Applies to new messages only.")
                        .arg(automatic ? "on" : "off"));
    options->addWidget(box, options->rowCount(), 0, 1, 2);
    autoBoxes.insert(it.key(), box);
    coordinationSearch += " " + label;
  }
  flightLists->addWidget(coordination);
  auto* vfrHeading = new QLabel("VFR List");
  auto headingFont = vfrHeading->font();
  headingFont.setBold(true);
  vfrHeading->setFont(headingFont);
  flightLists->addWidget(vfrHeading, 0, Qt::AlignLeft);
  struct ListField {
    QString key;
    QLabel* label;
    QWidget* editor;
    QJsonValue initial;
    std::function<QJsonValue()> read;
  };
  QList<ListField> listFields;
  auto* form = new QGridLayout;
  flightLists->addLayout(form);
  const auto field = [&](QString key, QString name, QWidget* editor,
                         QJsonValue initial, std::function<QJsonValue()> read) {
    auto* label = new QLabel(name);
    editor->setAccessibleName(name);
    editor->setObjectName("vfrList_" + key);
    form->addWidget(label, listFields.size(), 0);
    form->addWidget(editor, listFields.size(), 1);
    listFields.append({key, label, editor, initial, std::move(read)});
  };
  auto* title = new QLineEdit(vfrList_.value("title").toString("VFR LIST"));
  field("title", "Title", title, "VFR LIST", [title] { return title->text(); });
  const auto check = [&](QString key, QString name, bool initial) {
    auto* box = new QCheckBox;
    box->setChecked(vfrList_.value(key).toBool(initial));
    field(key, name, box, initial, [box] { return box->isChecked(); });
  };
  check("showTitle", "Show Title", true);
  check("acid", "Show ACID", true);
  check("beacon", "Show Beacon Code", true);
  check("destination", "Show Destination Airport", false);
  check("numbers", "Show Tabular Line Numbers", true);
  const auto choice = [&](QString key, QString name, QStringList options) {
    auto* combo = new QComboBox;
    combo->addItems(options);
    combo->setCurrentText(vfrList_.value(key).toString(options.first()));
    field(key, name, combo, options.first(),
          [combo] { return combo->currentText(); });
  };
  choice("sort", "Sort By", {"ACID", "Entry Time", "Beacon Code"});
  choice("order", "List Order", {"Top-Down", "Bottom-Up"});
  choice("include", "Include Flights",
         {"All VFR", "Arrivals", "Departures", "Pending", "Tracked"});
  for (const QString& key : {QStringLiteral("x"), QStringLiteral("y")}) {
    auto* coordinate = new QSpinBox;
    coordinate->setRange(0, 100);
    coordinate->setSuffix("%");
    int initial = key == "x" ? 5 : 80;
    coordinate->setValue(vfrList_.value(key).toInt(initial));
    field(
        key,
        key == "x" ? "Default Position From Left" : "Default Position From Top",
        coordinate, initial, [coordinate] { return coordinate->value(); });
  }
  check("removeTerminated", "Remove Terminated Flight Plans", true);
  check("marks", "Show Special State Characters", true);
  auto* empty = new QLabel("No Matching Settings", dialog);
  empty->setAlignment(Qt::AlignCenter);
  sections->addWidget(empty);
  empty->hide();
  sections->addStretch();
  QObject::connect(
      search, &QLineEdit::textChanged, dialog, [=](const QString& text) {
        scroll->verticalScrollBar()->setValue(0);
        const auto query = text.trimmed();
        const bool allColors =
            paletteTitle.contains(query, Qt::CaseInsensitive);
        bool hasColors = false;
        for (auto* row : fields) {
          const bool match =
              allColors || row->title().contains(query, Qt::CaseInsensitive);
          hasColors |= match;
          row->setVisible(match);
        }
        palette->parentWidget()->setVisible(hasColors);
        const bool showAlerts =
            QStringLiteral(
                "Alerts Conflict Alert CA Prediction Lookahead Seconds")
                .contains(query, Qt::CaseInsensitive);
        const bool showDuration =
            QStringLiteral("Alerts CA MCI MSAW Alert Sound Duration Seconds")
                .contains(query, Qt::CaseInsensitive);
        durationLabel->setVisible(showDuration);
        duration->setVisible(showDuration);
        alertLabel->setVisible(showAlerts);
        seconds->setVisible(showAlerts);
        const bool showCode =
            QStringLiteral("Alerts Default MCI Suppression Code")
                .contains(query, Qt::CaseInsensitive);
        codeLabel->setVisible(showCode);
        defaultCode->setVisible(showCode);
        alerts->parentWidget()->setVisible(showAlerts || showDuration ||
                                           showCode);
        bool hasMatch = hasColors || showAlerts || showDuration || showCode;
        for (auto* selector : {stipple, font}) {
          const auto choices = selector->findChild<QButtonGroup*>()->buttons();
          const bool match = std::any_of(
              choices.cbegin(), choices.cend(), [&](const auto* button) {
                return button->accessibleName().contains(query,
                                                         Qt::CaseInsensitive);
              });
          selector->setVisible(match);
          hasMatch = hasMatch || match;
        }
        bool anyVolume = false;
        for (int i = 0;
             i < volumeGrid->rowCount() && i < directionFields.size(); ++i) {
          auto* label =
              static_cast<QLabel*>(volumeGrid->itemAtPosition(i, 0)->widget());
          const bool match =
              (QStringLiteral("ATPA Qualification LDR DIR ") + label->text())
                  .contains(query, Qt::CaseInsensitive);
          label->setVisible(match);
          directionFields.value(label->text())->setVisible(match);
          anyVolume |= match;
        }
        qualification->parentWidget()->setVisible(anyVolume);
        hasMatch |= anyVolume;
        const bool allPositions =
            QStringLiteral("Position Symbols Include Controller Subset")
                .contains(query, Qt::CaseInsensitive);
        int visiblePositions = 0;
        for (auto* item : positions) {
          positionGrid->removeWidget(item);
          const bool match =
              allPositions || item->text().contains(query, Qt::CaseInsensitive);
          item->setVisible(match);
          if (match) {
            positionGrid->addWidget(item, visiblePositions / columns,
                                    visiblePositions % columns,
                                    Qt::AlignCenter);
            ++visiblePositions;
          }
        }
        const bool allBeacons =
            QStringLiteral("Adapted Beacon Codes Position Symbol")
                .contains(query, Qt::CaseInsensitive);
        const bool showVfr =
            allBeacons || vfr->text().contains(query, Qt::CaseInsensitive);
        bool showBeacons = showVfr;
        for (int i = 0; i < mappings->count(); ++i) {
          auto* row = mappings->itemAt(i)->widget();
          const bool match = allBeacons ||
                             row->findChild<QLineEdit*>("beaconCode")
                                 ->text()
                                 .contains(query) ||
                             row->findChild<QLineEdit*>("beaconSymbol")
                                 ->text()
                                 .contains(query, Qt::CaseInsensitive);
          row->setVisible(match);
          showBeacons |= match;
        }
        beacons->parentWidget()->setVisible(showBeacons);
        vfr->setVisible(showVfr);
        subset->setVisible(visiblePositions > 0);
        symbols->parentWidget()->setVisible(visiblePositions > 0);
        hasMatch |= showBeacons;
        bool showLists = false;
        for (const auto& f : listFields) {
          QString terms =
              QStringLiteral("Flight Data Lists VFR List ") + f.label->text();
          if (auto* combo = qobject_cast<QComboBox*>(f.editor))
            for (int i = 0; i < combo->count(); ++i)
              terms += ' ' + combo->itemText(i);
          const bool match = terms.contains(query, Qt::CaseInsensitive);
          f.label->setVisible(match);
          f.editor->setVisible(match);
          showLists |= match;
        }
        vfrHeading->setVisible(showLists);
        const bool showCoordination =
            coordinationSearch.contains(query, Qt::CaseInsensitive);
        coordination->setVisible(showCoordination);
        showLists |= showCoordination;
        flightLists->parentWidget()->setVisible(showLists);
        hasMatch |= showLists;
        empty->setVisible(!hasMatch && visiblePositions == 0);
      });
  layout->addSpacing(6);
  auto* buttons = new QDialogButtonBox(
      QDialogButtonBox::Save | QDialogButtonBox::Cancel, dialog);
  layout->addWidget(buttons);
  auto inputs = directionFields.values();
  inputs.append(defaultCode);
  const auto validate = [inputs, buttons, custom, chooseCustom] {
    const bool valid = std::all_of(
        inputs.cbegin(), inputs.cend(),
        [](const auto* edit) { return edit->hasAcceptableInput(); });
    buttons->button(QDialogButtonBox::Save)
        ->setEnabled(valid && (!chooseCustom->isChecked() || custom->valid()));
  };
  for (auto* field : inputs)
    QObject::connect(field, &QLineEdit::textChanged, dialog, validate);
  QObject::connect(custom, &StippleEditor::validityChanged, dialog, validate);
  QObject::connect(chooseCustom, &QPushButton::toggled, dialog, validate);
  QObject::connect(buttons, &QDialogButtonBox::rejected, dialog,
                   &QDialog::reject);
  QObject::connect(
      buttons, &QDialogButtonBox::accepted, dialog,
      [this, search, scroll, custom, fields, positions, directionFields, dialog,
       vfr, mappings, listFields, infer, titleTime, autoBoxes, seconds,
       duration, defaultCode] {
        if (stipple_ == WxStipple::Custom && !custom->valid()) return;
        auto warn = [&](ColorRow* row) {
          if (!row->isVisible()) search->clear();
          QMessageBox error(QMessageBox::Warning, "Invalid Color",
                            QStringLiteral("Invalid Color rgb(%1) in %2")
                                .arg(row->input()->text(), row->title()),
                            QMessageBox::Ok, dialog);
          error.setTextFormat(Qt::PlainText);
          error.exec();
          row->input()->setFocus();
          scroll->ensureWidgetVisible(row->input());
        };
        if (stipple_ == WxStipple::Custom) {
          if (auto* invalid = custom->invalidColor()) {
            warn(invalid);
            return;
          }
        }
        QJsonObject beaconSymbols;
        for (int i = 0; i < mappings->count(); ++i) {
          auto* row = mappings->itemAt(i)->widget();
          auto* key = row->findChild<QLineEdit*>("beaconCode");
          auto* value = row->findChild<QLineEdit*>("beaconSymbol");
          if (!key->hasAcceptableInput() || !value->hasAcceptableInput() ||
              beaconSymbols.contains(key->text())) {
            QMessageBox::warning(
                dialog, "Adapted Beacon Codes",
                "Enter a unique octal code (4321) or bank (43**) and one "
                "position symbol for each row.");
            return;
          }
          beaconSymbols.insert(key->text(), value->text().toUpper());
        }
        ColorOverrides changes;
        for (const auto& role : defaults_) {
          auto* row = fields.value(role.key);
          const auto value = row->color();
          if (!value.isValid()) {
            warn(row);
            return;
          }
          if (value != overrides_.value(role.key, role.color))
            changes.insert(role.key, value == role.color ? QColor{} : value);
        }
        try {
          if (custom->valid() && !custom->invalidColor() &&
              custom_ != custom->value()) {
            if (saveCustom_) saveCustom_(custom->value());
            custom_ = custom->value();
          }
          if (!changes.isEmpty()) {
            auto updated = overrides_;
            applyColorChanges(updated, changes);
            save_(changes, updated);
            overrides_ = std::move(updated);
          }
          if (seconds->value() != caLookahead_) {
            if (saveCaLookahead_) saveCaLookahead_(seconds->value());
            caLookahead_ = seconds->value();
          }
          if (duration->value() != alertDuration_ ||
              defaultCode->text() != mciDefaultCode_) {
            if (saveAlertDuration_)
              saveAlertDuration_(duration->value(), defaultCode->text());
            mciDefaultCode_ = defaultCode->text();
            alertDuration_ = duration->value();
          }
          auto settings = coordinationSettings_;
          auto automatic = settings.value("autoAcknowledge").toObject();
          for (auto it = autoBoxes.cbegin(); it != autoBoxes.cend(); ++it) {
            const auto checked = it.value()->isChecked();
            if (checked == coordinationDefaults_.value(it.key())
                               .toObject()
                               .value("autoAcknowledge")
                               .toBool())
              automatic.remove(it.key());
            else
              automatic[it.key()] = checked;
          }
          if (automatic.isEmpty())
            settings.remove("autoAcknowledge");
          else
            settings["autoAcknowledge"] = automatic;
          if (infer->isChecked())
            settings.remove("inferDepartures");
          else
            settings["inferDepartures"] = false;
          if (titleTime->value() == 30)
            settings.remove("titleSeconds");
          else
            settings["titleSeconds"] = titleTime->value();
          if (settings != coordinationSettings_) {
            if (saveCoordinationSettings_) saveCoordinationSettings_(settings);
            coordinationSettings_ = settings;
          }
          QJsonObject list = vfrList_;
          for (const auto& f : listFields) {
            const auto value = f.read();
            if (value == f.initial)
              list.remove(f.key);
            else
              list.insert(f.key, value);
          }
          if (list != vfrList_) {
            if (saveVfrList_) saveVfrList_(list);
            vfrList_ = list;
          }
          if (beaconSymbols != beaconSymbols_) {
            if (saveBeaconSymbols_) saveBeaconSymbols_(beaconSymbols);
            beaconSymbols_ = beaconSymbols;
          }
          if (vfr->isChecked() != vfrSymbol_) {
            if (saveVfrSymbol_) saveVfrSymbol_(vfr->isChecked());
            vfrSymbol_ = vfr->isChecked();
          }
          QStringList selected = subsetSymbols_;
          for (const auto* item : positions) {
            if (!item->isChecked())
              selected.removeAll(item->text());
            else if (!selected.contains(item->text()))
              selected.append(item->text());
          }
          if (selected != subsetSymbols_) {
            saveSymbols_(selected);
            subsetSymbols_ = std::move(selected);
          }
          auto updated = directions_;
          for (auto it = directionFields.cbegin(); it != directionFields.cend();
               ++it) {
            if (it.value()->text().isEmpty())
              updated.remove(it.key());
            else
              updated.insert(it.key(), it.value()->text());
          }
          if (updated != directions_) {
            saveDirections_(updated);
            directions_ = updated;
          }
          dialog->accept();
        } catch (const std::exception& error) {
          QMessageBox::warning(dialog, "Could Not Save Adaptation",
                               QString::fromUtf8(error.what()));
        }
      });
  showSearchDialog(dialog);
}
}  // namespace stars::ui
