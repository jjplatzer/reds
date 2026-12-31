#include "communications.h"

#include <QAbstractListModel>
#include <QDesktopServices>
#include <QFile>
#include <QFileDialog>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStandardPaths>
#include <QStyle>
#include <QTimeZone>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <tuple>
#include <utility>

#include "atcaudio.h"
#include "playback.h"
#include "scrollbar.h"
#include "theme.h"
#include "transcript.h"

namespace stars::ui {
namespace {
constexpr int kFeedHeight = 52;
// The radar pane handles native Shift taps only while its SDL window has
// focus. Watch the dialog's controls too, cancelling on chords and clicks.
class DialogInput final : public QObject {
 public:
  DialogInput(QWidget* window, AtcAudio& audio, QLineEdit* search)
      : QObject(window), audio_(audio), search_(search) {
    window->installEventFilter(this);
    for (auto* child : window->findChildren<QWidget*>())
      child->installEventFilter(this);
  }

 private:
  bool eventFilter(QObject* target, QEvent* event) override {
    if (event->type() == QEvent::MouseButtonPress && search_->hasFocus() &&
        target != search_ &&
        !search_->isAncestorOf(qobject_cast<QWidget*>(target)))
      search_->clearFocus();
    if (event->type() == QEvent::WindowDeactivate ||
        event->type() == QEvent::MouseButtonPress)
      pending_ = false;
    if (event->type() != QEvent::KeyPress &&
        event->type() != QEvent::KeyRelease)
      return false;
    auto* key = static_cast<QKeyEvent*>(event);
    if (key->key() != Qt::Key_Shift ||
        (key->modifiers() & ~Qt::ShiftModifier) || audio_.mount().isEmpty()) {
      pending_ = false;
      return false;
    }
    if (event->type() == QEvent::KeyPress)
      pending_ = !key->isAutoRepeat();
    else if (std::exchange(pending_, false))
      emit audio_.playRequested();
    return true;
  }
  AtcAudio& audio_;
  QLineEdit* search_;
  bool pending_{};
};

constexpr int kAirportRole = Qt::UserRole + 2;
constexpr int kHeadingRole = Qt::UserRole + 1;
struct Feed {
  QString title, facility, mount, search, airport;
  QStringList channels, labels;
  bool fromTitle = false;
};

QString normalizedMHz(const QString& value) {
  return value.section('.', 0, 0) + '.' +
         value.section('.', 1).leftJustified(3, '0');
}

Feed parseFeed(const QJsonObject& row) {
  Feed feed;
  feed.mount = row["mount_id"].toString().trimmed();
  feed.title = row["title"].toString().simplified();
  if (feed.title.isEmpty() || feed.mount.isEmpty()) return {};
  const auto airport = row["icao"].toString().simplified().toUpper();
  feed.airport = airport;
  feed.facility = feed.title;
  if (!airport.isEmpty() &&
      feed.facility.startsWith(airport + ' ', Qt::CaseInsensitive))
    feed.facility.remove(0, airport.size() + 1);
  if (!airport.isEmpty() &&
      !feed.title.startsWith(airport, Qt::CaseInsensitive))
    feed.title.prepend(airport + "  ·  ");
  feed.search = feed.title + ' ' + feed.mount;
  static const QRegularExpression mhz("^[0-9]{2,3}(?:[.][0-9]{1,4})?$");
  for (const auto& channel : row["frequencies"].toArray()) {
    const auto f = channel.toObject();
    const auto value = f["frequency"].toString().trimmed();
    if (!mhz.match(value).hasMatch()) continue;
    const auto frequency = normalizedMHz(value);
    const auto label = f["title"].toString().simplified();
    if (!feed.channels.contains(frequency)) feed.channels.append(frequency);
    feed.labels.append(frequency + "  " + label);
    feed.search += ' ' + label;
  }
  // Directory-only entries sometimes name the channels explicitly. Mount
  // numbers can be stale and runway/sector numbers are not frequencies.
  if (feed.channels.isEmpty()) {
    static const QRegularExpression namedChannel(
        R"((?<![\w.])(?:11[89]|12[0-9]|13[0-6]|22[5-9]|2[3-9][0-9]|3[0-9]{2})[.][0-9]{1,3}(?![\w.]))");
    auto matches = namedChannel.globalMatch(feed.title);
    while (matches.hasNext()) {
      const auto frequency = normalizedMHz(matches.next().captured());
      if (!feed.channels.contains(frequency)) feed.channels.append(frequency);
    }
    feed.fromTitle = !feed.channels.isEmpty();
  }
  // Some directory titles repeat the channel at the end of the name.
  static const QRegularExpression trailingChannels(
      R"((?:\s+\(?\d{3}\.\d{1,4}(?:\s*/\s*\d{3}\.\d{1,4})*\s*(?:MHz)?\)?)$)",
      QRegularExpression::CaseInsensitiveOption);
  if (!feed.channels.isEmpty()) feed.facility.remove(trailingChannels);
  feed.search = feed.search.toCaseFolded();
  return feed;
}

class FeedModel final : public QAbstractListModel {
 public:
  FeedModel(const QString& path, QObject* parent) : QAbstractListModel(parent) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return;
    QHash<QString, int> mounts;
    while (!file.atEnd()) {
      auto feed = parseFeed(QJsonDocument::fromJson(file.readLine()).object());
      if (feed.mount.isEmpty()) continue;
      const auto prior = mounts.constFind(feed.mount);
      if (prior == mounts.cend()) {
        mounts.insert(feed.mount, int(feeds_.size()));
        feeds_.append(std::move(feed));
        continue;
      }
      // Airport aliases can list different channels for a shared receiver.
      // Combine tables, but never mix title guesses into a real table.
      auto& existing = feeds_[*prior];
      if (!feed.channels.isEmpty() && (existing.channels.isEmpty() ||
                                       (existing.fromTitle && !feed.fromTitle)))
        std::swap(feed, existing);
      if (feed.airport != existing.airport) existing.airport.clear();
      if (feed.fromTitle == existing.fromTitle) {
        for (const auto& channel : feed.channels)
          if (!existing.channels.contains(channel))
            existing.channels.append(channel);
        for (const auto& label : feed.labels)
          if (!existing.labels.contains(label)) existing.labels.append(label);
      }
      existing.search += ' ' + feed.search;
    }
    std::sort(feeds_.begin(), feeds_.end(), [](const Feed& a, const Feed& b) {
      if (a.channels.isEmpty() != b.channels.isEmpty())
        return !a.channels.isEmpty();
      if (a.fromTitle != b.fromTitle) return !a.fromTitle;
      return std::tie(a.title, a.mount) < std::tie(b.title, b.mount);
    });
  }
  bool empty() const { return feeds_.isEmpty(); }

  int rowCount(const QModelIndex& parent = {}) const override {
    return parent.isValid() ? 0 : int(matches_.size());
  }

  QVariant data(const QModelIndex& index, int role) const override {
    if (!index.isValid() || index.row() >= rowCount()) return {};
    const auto& feed = feeds_[matches_[index.row()]];
    if (role == Qt::UserRole) return feed.mount;
    if (role == kAirportRole) return feed.airport;
    if (role == kHeadingRole) {
      auto heading =
          QStringLiteral(
              "<span style=\"font-family: %1; font-weight: 900\">%2</span>")
              .arg(interBlackFont().family(), feed.facility.toHtmlEscaped());
      if (!feed.channels.isEmpty())
        heading += " (" + feed.channels.join(", ") + " MHz)";
      return heading;
    }
    if (role == Qt::SizeHintRole) return QSize(0, kFeedHeight);
    if (role == Qt::ToolTipRole)
      return (feed.title + '\n' + feed.mount + '\n' + feed.labels.join('\n'))
          .toHtmlEscaped()
          .replace('\n', "<br>");
    if (role != Qt::DisplayRole) return {};
    const auto channels =
        feed.channels.isEmpty()
            ? tr("Frequency unavailable in catalogue")
            : feed.channels.join("  ·  ") + " MHz" +
                  (feed.fromTitle ? tr(" (from title)") : QString{});
    return feed.title + '\n' + channels;
  }

  void filter(const QString& text) {
    const auto terms =
        text.simplified().toCaseFolded().split(' ', Qt::SkipEmptyParts);
    QStringList names, frequencies;
    static const QRegularExpression channel(
        "^(?:[0-9]{2,3}[.][0-9]{0,4}|[0-9]{3,7})$");
    for (auto term : terms) {
      if (channel.match(term).hasMatch()) {
        if (term.size() > 3 && !term.contains('.')) term.insert(3, '.');
        frequencies.append(term);
      } else {
        names.append(term);
      }
    }
    beginResetModel();
    matches_.clear();
    if (terms.isEmpty()) {
      endResetModel();
      return;
    }
    for (int i = 0; i < feeds_.size(); ++i) {
      const auto& feed = feeds_[i];
      if (std::ranges::all_of(
              names,
              [&](const auto& name) { return feed.search.contains(name); }) &&
          std::ranges::all_of(frequencies, [&](const auto& prefix) {
            return std::ranges::any_of(feed.channels, [&](const auto& f) {
              return f.startsWith(prefix);
            });
          })) {
        matches_.append(i);
      }
    }
    endResetModel();
  }

 private:
  QList<Feed> feeds_;
  QList<int> matches_;
};
}  // namespace

void addCommunicationsSearch(QVBoxLayout* layout, const QString& catalogPath) {
  auto* search = addDialogSearch(layout, "communicationsSearch",
                                 QObject::tr("Search Communications"));
  layout->setSpacing(0);
  auto* status = new QLabel;
  status->setObjectName("feedStatus");
  status->setWordWrap(true);
  layout->addWidget(status);
  auto* model = new FeedModel(catalogPath, layout->parentWidget());
  status->hide();
  if (model->empty()) {
    status->setText(
        QObject::tr("No LiveATC feeds loaded. Add a feeds.jsonl catalogue and "
                    "reopen Communications."));
    status->setToolTip(catalogPath);
  } else {
    status->setText(QObject::tr("No matches in local catalogue"));
  }
  auto* list = new QListView;
  list->setObjectName("feedList");
  list->setAccessibleName(QObject::tr("LiveATC feeds"));
  list->setModel(model);
  list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  list->setUniformItemSizes(true);
  list->setMouseTracking(true);
  installOverlayScrollbar(list);
  layout->addWidget(list, 1);
  const auto update = [model, status, search, list] {
    const bool expanded = !search->text().trimmed().isEmpty();
    if (expanded != search->property("expanded").toBool()) {
      search->setProperty("expanded", expanded);
      search->style()->unpolish(search);
      search->style()->polish(search);
    }
    const int rows = model->rowCount();
    status->setVisible(expanded && !rows);
    list->setVisible(rows > 0);
    list->setMaximumHeight(std::min(rows, QWIDGETSIZE_MAX / kFeedHeight) *
                               kFeedHeight +
                           2 * list->frameWidth());
  };
  QObject::connect(search, &QLineEdit::textChanged, model, &FeedModel::filter);
  QObject::connect(model, &QAbstractItemModel::modelReset, status, update);
  layout->addStretch();
  update();
}

namespace {
class Waveform final : public QWidget {
 public:
  explicit Waveform(const AtcAudio& audio) : audio_(audio) {
    setMinimumHeight(216);
    setAccessibleName(tr("Next 60 seconds of ATC audio"));
    connect(&audio_, &AtcAudio::moved, this, [this] { update(); });
  }

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    const auto now = audio_.position();
    auto font = p.font();
    font.setPixelSize(11);
    p.setFont(font);
    const QRect plot = rect().adjusted(0, 22, 0, 0);
    if (plot.isEmpty()) return;
    p.fillRect(plot, QColor("#C0C0C0"));
    const int center = plot.center().y();
    const int radius = plot.height() / 2;
    p.setPen(Qt::black);
    p.drawLine(0, center, width() - 1, center);
    p.setPen(QColor("#C4C6D9"));
    const int ticks = plot.width() >= 620 ? 6 : 3;
    for (int i = 0; i <= ticks; ++i) {
      const int x = (plot.width() - 1) * i / ticks;
      const auto label = QDateTime::fromMSecsSinceEpoch(now + i * 60000 / ticks,
                                                        QTimeZone::utc())
                             .toString("HH:mm:ss");
      const int w = p.fontMetrics().horizontalAdvance(label);
      p.drawText(std::clamp(x - w / 2, 0, std::max(0, width() - w)), 15, label);
    }
    // Show signed extrema outside and RMS energy inside each column.
    p.setClipRect(plot);
    for (int x = 0; x < plot.width(); ++x) {
      const auto level =
          audio_.level(now + qint64(x) * 60000 / plot.width(),
                       now + qint64(x + 1) * 60000 / plot.width());
      const int high = qRound(radius * level.high / 32768.0);
      const int low = qRound(-radius * level.low / 32768.0);
      if (!high && !low) continue;
      const int rms = qRound(radius * std::sqrt(level.power) / 32768.0);
      p.setPen(QColor("#3232C8"));
      p.drawLine(x, center - high, x, center + low);
      if (rms) {
        p.setPen(QColor("#6464DC"));
        p.drawLine(x, center - std::min(rms, high), x,
                   center + std::min(rms, low));
      }
    }
    if (!audio_.covered()) {
      p.setPen(Qt::black);
      p.drawText(plot, Qt::AlignCenter, tr("Outside recording"));
    }
  }

 private:
  const AtcAudio& audio_;
};
}  // namespace

void addRecordingPanel(QVBoxLayout* layout, AtcAudio& audio, Playback& playback,
                       const STARSPane* scope) {
  auto* window = layout->parentWidget();
  auto* search = window->findChild<QLineEdit*>("communicationsSearch");
  auto* list = window->findChild<QListView*>("feedList");
  auto* panel = new QWidget(window);
  layout->insertWidget(layout->count() - 1, panel);
  auto* box = new QVBoxLayout(panel);
  box->setContentsMargins(0, 16, 0, 0);
  auto* title = new QLabel;
  title->setObjectName("atcFeed");
  title->setTextFormat(Qt::RichText);
  title->setWordWrap(true);
  box->addWidget(title);
  auto* wave = new Waveform(audio);
  box->addWidget(wave);
  auto* info = new QLabel;
  info->setWordWrap(true);
  info->setMinimumHeight(2 * info->fontMetrics().height() + 2);
  box->addWidget(info);
  auto* offset = new QSpinBox;
  offset->setObjectName("atcOffset");
  auto* offsetLabel = new QLabel(QObject::tr("Audio Advance"));
  offsetLabel->setBuddy(offset);
  offset->setSuffix(" ms");
  offset->setRange(-60000, 60000);
  offset->setSingleStep(100);
  offset->setKeyboardTracking(false);
  offset->setToolTip(QObject::tr(
      "Positive values play audio earlier. Saved for this receiver."));
  QObject::connect(offset, &QSpinBox::valueChanged, &audio,
                   &AtcAudio::setOffset);
  auto* timing = new QHBoxLayout;
  timing->addWidget(offsetLabel, 1);
  timing->addWidget(offset);
  box->addLayout(timing);
  auto* actions = new QHBoxLayout;
  box->addLayout(actions);
  auto* archive = new QPushButton(QObject::tr("Open LiveATC Archive"));
  auto* load = new QPushButton(QObject::tr("Open MP3…"));
  auto* remove = new QPushButton(QObject::tr("Remove"));
  auto* transcribe = new QPushButton(QObject::tr("Transcribe"));
  for (auto* button : {archive, load, transcribe, remove}) {
    button->setAutoDefault(false);
    button->setMinimumHeight(30);
    actions->addWidget(button);
  }
  new Transcript(audio, playback, box, transcribe, scope);
  new DialogInput(window, audio, search);
  const auto refresh = [=, &audio] {
    panel->setVisible(!audio.title().isEmpty() &&
                      search->text().trimmed().isEmpty());
    title->setText(audio.title());
    wave->setVisible(!audio.clip().pcm.isEmpty());
    wave->update();
    archive->setVisible(!audio.mount().isEmpty());
    load->setVisible(!audio.mount().isEmpty());
    const QSignalBlocker block(offset);
    offset->setValue(audio.offset());
    offsetLabel->setVisible(!audio.mount().isEmpty());
    offset->setVisible(!audio.mount().isEmpty());
    const bool ready = !audio.next().pcm.isEmpty();
    archive->setText(audio.clip().pcm.isEmpty()
                         ? QObject::tr("Open LiveATC Archive")
                         : QObject::tr("Get Next Recording"));
    archive->setEnabled(!ready && !audio.decoding());
    load->setEnabled(!ready && !audio.decoding());
    QString message = audio.message();
    if (message.isEmpty()) {
      const auto utc = QDateTime::fromMSecsSinceEpoch(audio.requestedSlot(),
                                                      QTimeZone::utc())
                           .toString("dd MMM HH:mm 'UTC'");
      if (audio.decoding())
        message = QObject::tr("Preparing Recording\n%1").arg(utc);
      else if (ready)
        message = audio.next().aligned
                      ? QObject::tr("%1 Ready\nOverlap Aligned (%2 ms)")
                            .arg(utc)
                            .arg(audio.next().correction)
                      : QObject::tr("%1 Ready\nNominal Handoff").arg(utc);
      else
        message = QObject::tr("Watching Downloads\n%1").arg(utc);
    }
    if (audio.muted()) message.prepend(QObject::tr("ATC Muted  "));
    info->setText(message);
  };
  QObject::connect(&audio, &AtcAudio::changed, panel, refresh);
  QObject::connect(search, &QLineEdit::textChanged, panel, refresh);
  const auto openArchive = [&audio, info] {
    if (!QDesktopServices::openUrl(audio.archiveUrl()))
      info->setText(QObject::tr("Could not open browser."));
  };
  const auto choose = [=, &audio, &playback](const QModelIndex& idx) {
    if (!idx.isValid()) return;
    audio.select(playback, idx.data(Qt::UserRole).toString(),
                 idx.data(kHeadingRole).toString(),
                 idx.data(kAirportRole).toString());
    search->clear();
    search->clearFocus();
    if (!audio.mount().isEmpty() && !audio.preparing())
      emit audio.archiveRequested();
  };
  QObject::connect(list, &QListView::clicked, panel, choose);
  QObject::connect(list, &QListView::activated, panel, choose);
  QObject::connect(search, &QLineEdit::returnPressed, panel,
                   [=] { choose(list->model()->index(0, 0)); });
  QObject::connect(remove, &QPushButton::clicked, &audio, &AtcAudio::clear);
  QObject::connect(archive, &QPushButton::clicked, panel, openArchive);
  QObject::connect(
      load, &QPushButton::clicked, panel, [panel, &audio, &playback] {
        if (audio.clip().pcm.isEmpty()) audio.pause(playback);
        auto* picker = new QFileDialog(
            panel, QObject::tr("Choose LiveATC recording"),
            QStandardPaths::writableLocation(QStandardPaths::DownloadLocation),
            "MP3 (*.mp3)");
        picker->setAttribute(Qt::WA_DeleteOnClose);
        picker->setFileMode(QFileDialog::ExistingFile);
        QObject::connect(picker, &QFileDialog::fileSelected, panel,
                         [&audio, &playback](const QString& path) {
                           audio.load(path, playback);
                         });
        picker->open();
      });
  refresh();
}
}  // namespace stars::ui
