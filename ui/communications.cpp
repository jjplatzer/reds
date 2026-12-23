#include "communications.h"

#include <QAbstractListModel>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QRegularExpression>
#include <QVBoxLayout>
#include <algorithm>
#include <tuple>

#include "scrollbar.h"
#include "theme.h"

namespace stars::ui {
namespace {
struct Feed {
  QString title, mount, search;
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
  int withFrequencies() const { return withFrequencies_; }

  QVariant data(const QModelIndex& index, int role) const override {
    if (!index.isValid() || index.row() >= rowCount()) return {};
    const auto& feed = feeds_[matches_[index.row()]];
    if (role == Qt::UserRole) return feed.mount;
    if (role == Qt::SizeHintRole) return QSize(0, 52);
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
    withFrequencies_ = 0;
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
        if (!feed.channels.isEmpty()) ++withFrequencies_;
      }
    }
    endResetModel();
  }

 private:
  QList<Feed> feeds_;
  QList<int> matches_;
  int withFrequencies_{};
};
}  // namespace

void addCommunicationsSearch(QVBoxLayout* layout, const QString& catalogPath) {
  auto* search = addDialogSearch(layout, "communicationsSearch",
                                 QObject::tr("Search Communications"));
  auto* status = new QLabel;
  status->setObjectName("feedCount");
  status->setWordWrap(true);
  layout->addWidget(status);
  auto* model = new FeedModel(catalogPath, layout->parentWidget());
  status->hide();
  if (model->empty()) {
    status->setText(
        QObject::tr("No LiveATC feeds loaded. Add a feeds.jsonl catalogue and "
                    "reopen Communications."));
    status->setToolTip(catalogPath);
    QObject::connect(search, &QLineEdit::textChanged, status,
                     [status](const QString& text) {
                       status->setVisible(!text.trimmed().isEmpty());
                     });
    layout->addStretch();
    return;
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
    status->setVisible(!search->text().trimmed().isEmpty());
    list->setVisible(model->rowCount() > 0);
    status->setText(
        model->rowCount()
            ? QObject::tr("Feeds found: %1  ·  With frequencies: %2")
                  .arg(model->rowCount())
                  .arg(model->withFrequencies())
            : QObject::tr("No matches in local catalogue"));
  };
  QObject::connect(search, &QLineEdit::textChanged, model, &FeedModel::filter);
  QObject::connect(model, &QAbstractItemModel::modelReset, status, update);
  layout->addStretch();
  update();
}
}  // namespace stars::ui
