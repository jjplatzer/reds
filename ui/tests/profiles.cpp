#include <SDL3/SDL.h>
#include <zstd.h>

#include <QApplication>
#include <QCheckBox>
#include <QColorSpace>
#include <QComboBox>
#include <QCursor>
#include <QDateTimeEdit>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFontInfo>
#include <QFrame>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QNetworkProxy>
#include <QPlainTextEdit>
#include <QScopeGuard>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QTextDocument>
#include <QTimeZone>
#include <QTimer>
#include <QToolButton>
#include <QUuid>
#include <QVBoxLayout>
#include <QtTest>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

#include "../stars/dcb.h"
#include "../stars/font.h"
#include "adaptation.h"
#include "alertaudio.h"
#include "atcaudio.h"
#include "aviation/callsigns.h"
#include "catalog.h"
#include "communications.h"
#include "net/tais.h"
#include "pane.h"
#include "playback.h"
#include "select.h"
#include "stars/cursors.h"
#include "stt/context.h"
#include "stt/engine.h"
#include "theme.h"
#include "transcript.h"
#include "util/resources.h"
#include "window.h"

using namespace stars::ui;
using stars::WxStipple;
#ifdef __APPLE__
void postNativeShift(SDL_Window*, bool right);
void postNativeKey(SDL_Window*, SDL_Keycode, bool shortcut = false,
                   bool option = false, bool direct = false);
bool postGermanDeadGrave(SDL_Window*);
bool sendNativeMouseMove(SDL_Window* window, float x, float y);
#endif

namespace {
bool hasId(const QList<SelectionOption>& options, const QString& id) {
  return std::any_of(options.begin(), options.end(),
                     [&id](const auto& option) { return option.id == id; });
}

QString labelFor(const QList<SelectionOption>& options, const QString& id) {
  for (const auto& option : options)
    if (option.id == id) return option.label;
  return {};
}
}  // namespace

class ProfileUiTest : public QObject {
  Q_OBJECT
 private slots:
  void callsignLookup() {
    using stars::aviation::airlineDesignators;
    QCOMPARE(stars::aviation::airlineTelephony(u"ALW"),
             QString("ALPHA LIMA WHISKY"));
    QCOMPARE(airlineDesignators(u"Alfa Lima Whiskey"), QStringList{"ALW"});
    QCOMPARE(airlineDesignators(u"Air Six"), QStringList{"ARSIX"});
    QCOMPARE(airlineDesignators(u"NASA"), QStringList{"NASA"});
    QCOMPARE(airlineDesignators(u"NOAA"), QStringList{"NOAA"});
    QCOMPARE(stars::aviation::airlineTelephony(u"NOA"), QString("NOAA"));
    QVERIFY(stars::aviation::knownTelephony(u"Alpok"));
    QVERIFY(airlineDesignators(u"Alpok").isEmpty());
    QVERIFY(!stars::aviation::knownTelephony(u"???"));
    QCOMPARE(stars::aviation::airlineTelephony(u" aal "), QString("AMERICAN"));
    QCOMPARE(airlineDesignators(u"  sky west "), QStringList{"SKW"});
    QCOMPARE(airlineDesignators(u"Blue-Streak"), QStringList{"JIA"});
    QCOMPARE(airlineDesignators(u"Ryan Air"), (QStringList{"RYA", "RYR"}));
    QCOMPARE(airlineDesignators(u"Ryanair"), (QStringList{"RYR", "RYA"}));
    QVERIFY(airlineDesignators(u"United 123").isEmpty());
    QVERIFY(airlineDesignators(u"").isEmpty());
    QVERIFY(stars::aviation::airlineTelephony(u"???").isEmpty());
  }
  void atcAlignment() {
    constexpr int ms = AtcClip::bytesPerMs;
    QByteArray first((AtcClip::slot + 5000) * ms, '\0');
    QByteArray second(4000 * ms, '\0');
    QVERIFY(!AtcClip::alignment(first, second));
    const auto add = [&](int time, int delta) {
      QByteArray pattern(200 * ms, char(time / 1000 + 5));
      pattern[0] = 42;
      second.replace(time * ms, pattern.size(), pattern);
      first.replace((AtcClip::slot + time + delta) * ms, pattern.size(),
                    pattern);
    };
    add(1000, -1872);
    QVERIFY(!AtcClip::alignment(first, second));
    add(2000, -1872);
    QCOMPARE(AtcClip::alignment(first, second).value_or(0), -1872);
    first.fill(0);
    add(1000, 550);
    add(2000, 550);
    QCOMPARE(AtcClip::alignment(first, second).value_or(0), 550);
    first.fill(0);
    add(1000, 550);
    add(2000, 975);
    QVERIFY(!AtcClip::alignment(first, second));
    add(2000, 550);
    QVERIFY(!AtcClip::alignment(first, second));  // Ambiguous second match.
  }
  void atcDownloads() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto now = QDateTime::currentSecsSinceEpoch();
    const auto midnight = QDateTime(
        QDateTime::fromSecsSinceEpoch(now, QTimeZone::utc()).date().addDays(-1),
        QTime(), QTimeZone::utc());
    const auto slot = midnight.addSecs(-1800);
    const auto stamp = QLocale::c().toString(slot, "MMM-dd-yyyy-hhmm") + "Z";
    const auto file = [&](QString prefix, QString suffix) {
      QFile f(directory.filePath(prefix + "-" + stamp + suffix));
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("not an mp3");
    };
    file("other", ".mp3");
    file("REDS-other", ".mp3");
    file("test-app", ".mp3.crdownload");
    Playback playback;
    playback.select(slot.toSecsSinceEpoch() + 10, now);
    playback.dataReady();
    AtcAudio audio(directory.path());
    audio.select(playback, "test_app", "Test");
    QVERIFY(!audio.preparing());
    QCOMPARE(audio.archiveUrl().fragment(),
             "reds=" + slot.toString("yyyyMMddhhmm"));
    file("REDS-test_app", " (1).mp3");
    QTRY_VERIFY(!audio.preparing() && !audio.message().isEmpty());
    QVERIFY(audio.clip().pcm.isEmpty());
    audio.sync(midnight.toMSecsSinceEpoch(), false);
    QCOMPARE(audio.requestedSlot(), midnight.toMSecsSinceEpoch());
    const auto id = QUuid::createUuid().toString();
    audio.select(playback, id, "Test");
    audio.setOffset(-450);
    QCOMPARE(audio.offset(), -450);
    audio.select(playback, "test_app", "Test");
    QCOMPARE(audio.offset(), 0);
    audio.select(playback, id, "Test");
    QCOMPARE(audio.offset(), -450);
    QSettings("REDS", "ATC Communications")
        .remove("liveatc/" + QString::fromLatin1(id.toUtf8().toHex()));
    audio.clear();
    QVERIFY(audio.mount().isEmpty());
  }
  void atcContext() {
    const stars::stt::Aircraft united{"UAL4510", "UAL4510", {}};
    const stars::stt::Aircraft other{"AAL4510", {}, {}};
    QCOMPARE(stars::stt::hint("United four five one zero.", {}, {}), "UAL4510");
    QCOMPARE(stars::stt::hint("4510, turn right", {}, {united}), "UAL4510");
    QVERIFY(stars::stt::hint("4510", {}, {united, other}).isEmpty());
    QVERIFY(stars::stt::hint("4510", {}, {other}).isEmpty());
    QVERIFY(
        stars::stt::hint("4510", {}, {{"AAL123", "UAL4510", {}}}).isEmpty());
    QVERIFY(
        stars::stt::hint("Heading 270", {}, {{"", "UAL270", {}}}).isEmpty());
    QVERIFY(stars::stt::hint("250 knots", {}, {{"", "UAL250", {}}}).isEmpty());
    QCOMPARE(stars::stt::hint("Direct Jelly runway 8 right", "KIAH", {}),
             "JELLI");
    QVERIFY(stars::stt::hint("Direct Jelly", "", {}).isEmpty());
    stars::stt::Engine engine;
    std::atomic_bool stop{false};
    QVERIFY(!engine.decode({}, {}, 8000, stop).error.isEmpty());
    stop = true;
    QVERIFY(
        engine.decode({}, QByteArray(16000, 0), 8000, stop).error.isEmpty());
  }
  void atcSpeakerChange() {
    const auto tone = [](double hz) {
      QByteArray pcm;
      for (int i = 0; i < AtcClip::rate * 2; ++i) {
        const qint16 sample = qint16(
            5000 * std::sin(2 * std::numbers::pi * hz * i / AtcClip::rate));
        pcm.append(reinterpret_cast<const char*>(&sample), sizeof(sample));
      }
      return pcm;
    };
    const auto gap = QByteArray(120 * AtcClip::bytesPerMs, 0);
    const auto first = tone(200);
    const auto second = tone(130);
    const QString text =
        "JetBlue 1936, speed at your discretion. Speed at our discretion, "
        "JetBlue 1936.";
    QCOMPARE(speakerChange(first + gap + second, text), 2120);
    QCOMPARE(speakerChange(first + gap + first, text), -1);
    QCOMPARE(speakerChange(first + second, text), -1);
    QCOMPARE(speakerChange(first + gap + second,
                           "JetBlue 1936, roger. Roger, Delta 1936."),
             -1);
  }
  void atcWindows() {
    AtcClip clip;
    clip.pcm.resize(17000 * AtcClip::bytesPerMs);
    clip.levels.resize(1700);
    QVERIFY(transmissions(clip).isEmpty());
    for (auto& level : clip.levels) level.power = 100000;
    for (int i = 50; i < 100; ++i) clip.levels[i].power = 0;
    const auto ranges = transmissions(clip);
    QCOMPARE(ranges.size(), 3);
    QCOMPARE(ranges[0].inputBegin, 0);
    QCOMPARE(ranges[0].inputEnd, 750);
    QCOMPARE(ranges[1].inputBegin, 750);
    QCOMPARE(ranges[1].inputEnd, 16000);
    QCOMPARE(ranges[2].inputBegin, 16000);
    QCOMPARE(ranges[2].inputEnd, 17000);
  }
  void atcTranscription() {
    const auto path = qEnvironmentVariable("REDS_TEST_MP3");
    if (path.isEmpty() || qEnvironmentVariableIsEmpty("REDS_QWEN_MODEL"))
      QSKIP("Local speech recording and model required");
    const auto start = AtcClip::start(path);
    QVERIFY(start);
    QTemporaryDir directory;
    Playback playback;
    playback.select(*start / 1000, *start / 1000 + 86400);
    playback.dataReady();
    AtcAudio audio(directory.path());
    const auto id = QUuid::createUuid().toString();
    const auto cleanup = qScopeGuard([&] {
      QSettings("REDS", "ATC Communications")
          .remove("liveatc/" + QString::fromLatin1(id.toUtf8().toHex()));
    });
    audio.select(playback, id, "Test");
    audio.load(path, playback);
    QTRY_VERIFY_WITH_TIMEOUT(audio.covered(), 30000);
    QDialog window;
    auto* layout = new QVBoxLayout(&window);
    addCommunicationsSearch(layout, directory.filePath("missing"));
    addRecordingPanel(layout, audio, playback);
    auto* button = window.findChild<QPushButton*>("atcTranscribe");
    auto* label = window.findChild<QLabel*>("atcTranscript");
    auto* progress = window.findChild<QLabel*>("atcCaptionProgress");
    QVERIFY(button && label && progress);
    const auto ranges = transmissions(audio.clip());
    QVERIFY(!ranges.isEmpty());
    const auto ms = ranges.first().begin;
    // A feed opens paused, often just before the first transmission.
    const auto lead = std::min<qint64>(ms, 1000);
    audio.sync(*start + ms - lead, false);
    button->click();
    QCOMPARE(button->text(), "Stop captions");
    QVERIFY(!label->isHidden());
    QVERIFY(!progress->isHidden());
    QVERIFY(progress->text().startsWith("Preparing captions"));
    if (lead) {
      QVERIFY(label->text().contains("Next transmission"));

      QTRY_VERIFY_WITH_TIMEOUT(
          label->text().startsWith("Caption ready") || !button->isChecked(),
          90000);
      audio.sync(*start + ms, false);
    } else {
      QVERIFY(label->text().startsWith("Caption pending"));
      QTRY_VERIFY_WITH_TIMEOUT(!label->text().startsWith("Caption pending"),
                               90000);
    }
    QVERIFY2(button->isChecked(), qPrintable(label->text()));
    QVERIFY(!playback.playing());
    const auto original = label->text();
    QVERIFY(!original.contains("Next transmission"));
    QVERIFY(!original.startsWith("Caption pending"));
    QVERIFY(!original.isEmpty());
    audio.setOffset(500);
    audio.sync(*start + ms - 500, false);
    QCOMPARE(label->text(), original);
    // A recording can extend past the half-hour handoff. Seek within its slot.
    QVERIFY(ranges.size() >= 4);
    const auto seek = ranges.at(ranges.size() / 2).begin;
    QVERIFY(seek < AtcClip::slot);
    // Finish a short recording without advancing playback. For a full
    // archive, check that the queue advances beyond the first transmission.
    if (ranges.size() <= 12) {
      QTRY_VERIFY_WITH_TIMEOUT(progress->text().startsWith("Recording ready") ||
                                   !button->isChecked(),
                               180000);
      QVERIFY2(button->isChecked(), qPrintable(label->text()));
      QVERIFY(progress->text().contains("Shift"));
    } else {
      QTRY_VERIFY_WITH_TIMEOUT(
          progress->text().contains("2 of ") || !button->isChecked(), 90000);
      QVERIFY2(button->isChecked(), qPrintable(label->text()));
    }
    QVERIFY(!playback.playing());
    audio.sync(*start + seek - 500, false);
    if (ranges.size() <= 12)
      QVERIFY(!label->text().startsWith("Caption pending"));
    audio.sync(*start + ms - 500, false);
    QCOMPARE(label->text(), original);
    button->click();
    button->click();
    QCOMPARE(label->text(), original);
    window.reject();
    QVERIFY(!button->isChecked());
    QVERIFY(label->isHidden());
  }
  void atcSelection() {
    QTemporaryDir directory;
    QFile file(directory.filePath("feeds.jsonl"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(
        R"json({"mount_id":"test","icao":"KABC","title":"KABC Test Tower (123.45)","frequencies":[{"frequency":"123.45"}]})json");
    file.close();
    Playback playback;
    const auto now = QDateTime::currentSecsSinceEpoch();
    playback.select(Playback::latest(now) - 120, now);
    playback.dataReady();
    playback.toggle(now);
    AtcAudio audio;
    QWidget window;
    auto* layout = new QVBoxLayout(&window);
    addCommunicationsSearch(layout, file.fileName());
    addRecordingPanel(layout, audio, playback);
    auto* search = window.findChild<QLineEdit*>("communicationsSearch");
    QSignalSpy request(&audio, &AtcAudio::archiveRequested);
    search->setText("123.45");
    QTest::keyClick(search, Qt::Key_Return);
    QVERIFY(!playback.playing());
    QCOMPARE(audio.mount(), "test");
    QCOMPARE(request.count(), 1);
    QVERIFY(search->text().isEmpty());
    auto* heading = window.findChild<QLabel*>("atcFeed");
    QTextDocument text;
    text.setHtml(heading->text());
    QCOMPARE(text.toPlainText(), "Test Tower (123.450 MHz)");
    QVERIFY(text.find("Test Tower").charFormat().fontWeight() >
            text.find("123.450").charFormat().fontWeight());
    QVERIFY(heading->wordWrap());
    auto* offset = window.findChild<QSpinBox*>("atcOffset");
    QVERIFY(offset->prefix().isEmpty());
    window.show();
    window.activateWindow();
    search->setFocus();
    QTRY_VERIFY(search->hasFocus());
    QCOMPARE(offset->geometry().right(), heading->geometry().right());
    QTest::mouseClick(heading, Qt::LeftButton);
    QVERIFY(!search->hasFocus());
    QSignalSpy play(&audio, &AtcAudio::playRequested);
    QTest::keyClick(search, Qt::Key_W, Qt::ShiftModifier);
    QCOMPARE(play.count(), 0);
    QTest::keyClick(search, Qt::Key_Shift);
    QCOMPARE(play.count(), 1);
  }
  void atcRecording() {
    const auto now = QDateTime::currentSecsSinceEpoch();
    const auto slot = (Playback::latest(now) - 3600) / 1800 * 1800;
    Playback playback;
    AtcAudio audio;
    audio.select(playback, "feed", "Test");
    QVERIFY(audio.mount().isEmpty());
    QVERIFY(!audio.message().isEmpty());
    playback.select(slot + 5, now);
    playback.dataReady();
    audio.select(playback, "feed", "Test");
    QVERIFY(!playback.playing());
    playback.toggle(now);
    QVERIFY(playback.playing());
    audio.select(playback, "other", "Other");
    QVERIFY(!playback.playing());
    QCOMPARE(audio.position(), playback.currentMs(now));
    playback.toggle(now);
    audio.toggleMute();
    QVERIFY(audio.muted());
    QVERIFY(playback.playing());
    audio.load("wrong.mp3", playback);
    QVERIFY(!playback.playing());
    QVERIFY(!audio.message().isEmpty());
    QVERIFY(!AtcClip::start("a-Dec-03-2026-1710Z.mp3"));
    const auto start = AtcClip::start("a-Dec-03-2026-1730Z (1).mp3");
    QVERIFY(start);
    QCOMPARE(*start,
             QDateTime(QDate(2026, 12, 3), QTime(17, 30), QTimeZone::utc())
                 .toMSecsSinceEpoch());
    AtcClip clip;
    clip.startMs = *start;
    clip.pcm.resize(AtcClip::rate * 2);
    QVERIFY(!clip.covers(*start - 1));
    QVERIFY(clip.covers(*start));
    QVERIFY(clip.covers(*start + 999));
    QVERIFY(!clip.covers(*start + 1000));

    QTemporaryDir directory;
    const auto stamp = QLocale::c().toString(
        QDateTime::fromSecsSinceEpoch(slot, QTimeZone::utc()),
        "MMM-dd-yyyy-hhmm");
    QFile bad(directory.filePath("feed-" + stamp + "Z.mp3"));
    QVERIFY(bad.open(QIODevice::WriteOnly));
    bad.write("invalid");
    bad.close();
    audio.load(bad.fileName(), playback);
    QVERIFY(audio.preparing());
    QTRY_VERIFY(!audio.preparing());
    QVERIFY(!audio.message().isEmpty());
    QVERIFY(audio.clip().pcm.isEmpty());
    QVERIFY(!playback.playing());
    audio.load(bad.fileName(), playback);
    audio.clear();
    QVERIFY(!audio.preparing());
    QVERIFY(audio.title().isEmpty());
  }
  void bundledCommunicationsCatalogue() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QWidget window;
    addCommunicationsSearch(new QVBoxLayout(&window),
                            stars::util::feedCataloguePath(directory.path()));
    auto* search = window.findChild<QLineEdit*>("communicationsSearch");
    auto* list = window.findChild<QListView*>("feedList");
    QVERIFY(search && list);
    search->setText("JFK Final 132.400");
    auto* model = list->model();
    QTRY_COMPARE(model->rowCount(), 2);
    QSet<QString> mounts;
    for (int i = 0; i < model->rowCount(); ++i)
      mounts.insert(model->index(i, 0).data(Qt::UserRole).toString());
    QCOMPARE(mounts,
             (QSet<QString>{"kjfk_bw_app_final", "kjfk_118_app_final"}));

    QFile local(directory.filePath("feeds.jsonl"));
    QVERIFY(local.open(QIODevice::WriteOnly));
    local.close();
    QCOMPARE(stars::util::feedCataloguePath(directory.path()),
             local.fileName());
  }

  void communicationsSearch() {
    QTemporaryDir directory;
    QFile file(directory.filePath("feeds.jsonl"));
    QWidget empty;
    addCommunicationsSearch(new QVBoxLayout(&empty), file.fileName());
    QVERIFY(empty.findChild<QLabel*>("feedStatus")->isHidden());
    empty.findChild<QLineEdit*>("communicationsSearch")->setText("KSFO");
    QVERIFY(!empty.findChild<QLabel*>("feedStatus")->isHidden());
    QVERIFY(
        empty.findChild<QLabel*>("feedStatus")->text().contains("No LiveATC"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(
        R"({"mount_id":"bay","icao":"KSFO","title":"NorCal Approach","frequencies":[{"title":"Foster","frequency":"120.350"},{"title":"Woodside","frequency":"135.65"}]}
invalid
{"mount_id":"bay","icao":"KOAK","title":"Oakland Departure"}
{"mount_id":"backup_135650","title":"Backup","icao":"KSFO","frequencies":[{"frequency":"bad"}]}
{"mount_id":"jfk","icao":"KJFK","title":"Tower","frequencies":[{"title":"Local","frequency":"119.1"}]}
)");
    file.close();
    QWidget window;
    addCommunicationsSearch(new QVBoxLayout(&window), file.fileName());
    auto* search = window.findChild<QLineEdit*>("communicationsSearch");
    auto* list = window.findChild<QListView*>("feedList");
    QVERIFY(search && list);
    auto* model = list->model();
    QCOMPARE(model->rowCount(), 0);
    QVERIFY(list->isHidden());
    QVERIFY(window.findChild<QLabel*>("feedStatus")->isHidden());
    search->setText("  ");
    QCOMPARE(model->rowCount(), 0);
    QVERIFY(list->isHidden());
    window.resize(490, 640);
    window.show();
    search->setText("KSFO");
    QTRY_COMPARE(model->rowCount(), 2);
    QTRY_COMPARE(list->viewport()->height(), 2 * list->sizeHintForRow(0));
    QCOMPARE(list->y(), search->geometry().bottom() + 1);
    QCOMPARE(list->width(), search->width());
    window.resize(490, 130);
    QTRY_VERIFY(list->viewport()->height() < 2 * list->sizeHintForRow(0));
    list->scrollToBottom();
    QTRY_VERIFY(list->visualRect(model->index(0, 0)).top() < 0);
    window.resize(490, 640);
    search->setText("KOAK 135650");
    QTRY_COMPARE(list->viewport()->height(), list->sizeHintForRow(0));
    QVERIFY(!list->isHidden());
    QCOMPARE(model->rowCount(), 1);
    QCOMPARE(model->index(0, 0).data(Qt::UserRole).toString(), "bay");
    for (const auto& query :
         QStringList{"135650", "135.65", "sfo WOODSIDE", "120.350 135.650"}) {
      search->setText(query);
      QCOMPARE(model->rowCount(), 1);
      QCOMPARE(model->index(0, 0).data(Qt::UserRole).toString(), "bay");
      QVERIFY(model->index(0, 0).data().toString().contains("135.650"));
    }
    search->setText("backup");
    QVERIFY(model->index(0, 0).data().toString().contains("unavailable"));
    search->setText("119100");
    QCOMPARE(model->index(0, 0).data(Qt::UserRole).toString(), "jfk");
    search->setText("jfk 135650");
    QCOMPARE(model->rowCount(), 0);
    search->clear();
    QCOMPARE(model->rowCount(), 0);
    QVERIFY(list->isHidden());
    QVERIFY(window.findChild<QLabel*>("feedStatus")->isHidden());
  }

  void communicationsChannelSources() {
    QTemporaryDir directory;
    QFile file(directory.filePath("feeds.jsonl"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(R"({"mount_id":"ord","title":"KORD Dep 126.625"}
{"mount_id":"pns","title":"KPNS App/Dep 127.35/278.8"}
{"mount_id":"unlisted_127350","title":"Final 28L/28R"}
{"mount_id":"shared","title":"Old 121.8/124.25"}
{"mount_id":"shared","title":"East","frequencies":[{"frequency":"118.9"}]}
{"mount_id":"shared","title":"West","frequencies":[{"frequency":"120.5"}]}
{"mount_id":"shared","title":"Backup 125.1"}
{"mount_id":"misc","title":"Other","frequencies":[{"frequency":"41.900"},{"frequency":"469.5875"}]}
)");
    file.close();
    QWidget window;
    addCommunicationsSearch(new QVBoxLayout(&window), file.fileName());
    auto* search = window.findChild<QLineEdit*>("communicationsSearch");
    auto* model = window.findChild<QListView*>("feedList")->model();
    search->setText("a");
    QCOMPARE(model->rowCount(), 3);
    QVERIFY(window.findChild<QLabel*>("feedStatus")->isHidden());
    search->setText("126625");
    QCOMPARE(model->rowCount(), 1);
    QVERIFY(model->index(0, 0).data().toString().contains("from title"));
    search->setText("127.350");
    QCOMPARE(model->rowCount(), 1);
    QVERIFY(model->index(0, 0).data().toString().contains("278.800"));
    search->setText("West 118900 120.5");
    QCOMPARE(model->rowCount(), 1);
    search->setText("41.9 4695875");
    QCOMPARE(model->rowCount(), 1);
    QVERIFY(model->index(0, 0).data().toString().contains("469.5875"));
    for (const auto& stale : QStringList{"121800", "124250", "125100"}) {
      search->setText(stale);
      QCOMPARE(model->rowCount(), 0);
    }
  }

  void msawAudio() {
    const QByteArray previous = SDL_GetHint(SDL_HINT_AUDIO_DRIVER);
    QVERIFY(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    const auto restore = qScopeGuard([&] {
      if (previous.isNull())
        SDL_ResetHint(SDL_HINT_AUDIO_DRIVER);
      else
        SDL_SetHint(SDL_HINT_AUDIO_DRIVER, previous.constData());
    });
    AlertAudio audio;
    audio.update(true, 5);
    QVERIFY(audio.playing());
    audio.update(false, 5);
    QVERIFY(!audio.playing());
    AlertAudio spc(":/resources/audio/spc.wav");
    spc.update(true, 5);
    QVERIFY(spc.playing());
    spc.update(false, 5);
    QVERIFY(!spc.playing());
  }

  void cursorTransitions() {
    if (!qEnvironmentVariableIsSet("STARS_TEST_PANE"))
      QSKIP("Requires native SDL access");
    Pane first("Cursor One"), second("Cursor Two");
    {
      stars::Cursors cursors({1, 1, 1}, -1);
      const auto crosshair = [&] { return cursors.at({50, 200}, {500, 500}); };
      const auto smallest = crosshair();
      const auto dcb = cursors.at({50, 1}, {500, 500});
      cursors.setScope({1, 1, 1}, 0);
      QCOMPARE(crosshair(), smallest);
      cursors.setScope({1, 1, 1}, 4);
      const auto largest = crosshair();
      QVERIFY(largest != smallest);
      cursors.setScope({1, 1, 1}, 5);
      QCOMPARE(crosshair(), largest);
      QCOMPARE(cursors.at({50, 1}, {500, 500}), dcb);
    }
#ifdef __APPLE__
    struct RestoreMouse {
      float x, y;
      RestoreMouse() { SDL_GetGlobalMouseState(&x, &y); }
      ~RestoreMouse() { SDL_WarpMouseGlobal(x, y); }
    } restore;
#endif
    SDL_WindowID firstId = 0, secondId = 0;
    int count = 0;
    auto** windows = SDL_GetWindows(&count);
    for (int i = 0; i < count; ++i) {
      if (QString::fromUtf8(SDL_GetWindowTitle(windows[i])) == "Cursor One")
        firstId = SDL_GetWindowID(windows[i]);
      if (QString::fromUtf8(SDL_GetWindowTitle(windows[i])) == "Cursor Two")
        secondId = SDL_GetWindowID(windows[i]);
    }
    SDL_free(windows);
    QVERIFY(firstId);
    QVERIFY(secondId);
    const auto motion = [](SDL_WindowID id, float x, float y) {
      SDL_Event e{};
      e.type = SDL_EVENT_MOUSE_MOTION;
      e.motion.windowID = id;
      e.motion.x = x;
      e.motion.y = y;
      return SDL_PushEvent(&e);
    };
    const auto leave = [](SDL_WindowID id) {
      SDL_Event e{};
      e.type = SDL_EVENT_WINDOW_MOUSE_LEAVE;
      e.window.windowID = id;
      return SDL_PushEvent(&e);
    };
    auto* arrow = SDL_GetDefaultCursor();
    QVERIFY(motion(firstId, 36, 60));
    auto* one = SDL_GetCursor();
    QVERIFY(one != arrow);
    QVERIFY(motion(secondId, 36, 60));
    auto* two = SDL_GetCursor();
    QVERIFY(two != arrow);
    QVERIFY(two != one);
    QVERIFY(motion(firstId, 36, 200));
    auto* crosshair = SDL_GetCursor();
    QVERIFY(crosshair != arrow);
    QVERIFY(crosshair != one);
    // Intentionally do not pump Qt/SDL or render a frame here. Every
    // transition must take effect at event arrival, not the 16ms timer.
    QElapsedTimer elapsed;
    elapsed.start();
    for (int i = 0; i < 500; ++i) {
      QVERIFY(motion(firstId, 36, 60));
      QCOMPARE(SDL_GetCursor(), one);
      QVERIFY(motion(firstId, 36, 200));
      QCOMPARE(SDL_GetCursor(), crosshair);
      QVERIFY(motion(firstId, 36, 60));
      QCOMPARE(SDL_GetCursor(), one);
      QVERIFY(motion(secondId, 36, 60));
      QCOMPARE(SDL_GetCursor(), two);
      QVERIFY(leave(firstId));
      QCOMPARE(SDL_GetCursor(),
               two);  // A stale leave cannot reset the new window.
      QVERIFY(leave(secondId));
      QCOMPARE(SDL_GetCursor(), arrow);
      QVERIFY(SDL_CursorVisible());
    }
    qInfo("3,000 cursor transitions, without a render/event-poll tick: %.2f ms",
          elapsed.nsecsElapsed() / 1e6);
    QVERIFY(motion(firstId, 36, 60));
    QCOMPARE(SDL_GetCursor(), one);
    QVERIFY(motion(firstId, 36, 12));
    QCOMPARE(SDL_GetCursor(), arrow);  // Toolbar.
    QVERIFY(motion(firstId, 2, 60));
    QCOMPARE(SDL_GetCursor(), arrow);  // Resize edge.
    QVERIFY(leave(firstId));
    // Draining queued input must not replay old cursor decisions.
    // Place the physical mouse on a toolbar too: a real native enter during
    // the drain may legitimately override the injected leave event.
    auto* front = SDL_GetWindowFromID(firstId);
    QVERIFY(SDL_RaiseWindow(front));
    QVERIFY(SDL_SyncWindow(front));
    SDL_WarpMouseInWindow(front, 36, 12);
    QTest::qWait(50);
    QCOMPARE(SDL_GetCursor(), arrow);
#ifdef __APPLE__
    // Confirm real Cocoa event delivery in the Qt-hosted application also
    // reaches the watch immediately, rather than only synthetic SDL input.
    auto* native = SDL_GetWindowFromID(firstId);
    QVERIFY(SDL_RaiseWindow(native));
    QTest::qWait(50);
    SDL_WarpMouseInWindow(native, 36, 60);
    QTest::qWait(50);
    for (int i = 0; i < 50; ++i) {
      QVERIFY(SDL_SetCursor(arrow));
      QVERIFY(sendNativeMouseMove(native, 37, 60));
      QCOMPARE(SDL_GetCursor(), one);
      QVERIFY(leave(firstId));
      QCOMPARE(SDL_GetCursor(),
               one);  // Late SDL focus event cannot override Cocoa.
      QVERIFY(sendNativeMouseMove(SDL_GetWindowFromID(secondId), 37, 60));
      QCOMPARE(SDL_GetCursor(), two);
      QVERIFY(sendNativeMouseMove(native, 37, 200));
      QCOMPARE(SDL_GetCursor(), crosshair);
    }
#endif
  }
  void referenceDisplay() {
    if (!qEnvironmentVariableIsSet("STARS_TEST_PANE"))
      QSKIP("Requires native SDL GPU access");
    Pane pane("Reference Display");
    QJsonObject saved;
    pane.configureMenu({}, [&](const QString& key, const QJsonValue& value) {
      saved.insert(key, value);
    });
    int count{};
    auto** windows = SDL_GetWindows(&count);
    QCOMPARE(count, 1);
    auto id = SDL_GetWindowID(windows[0]);
    SDL_free(windows);
    auto click = [&](float x, float y) {
      SDL_Event event{};
      event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
      event.button.windowID = id;
      event.button.button = SDL_BUTTON_LEFT;
      event.button.x = x;
      event.button.y = y;
      SDL_PushEvent(&event);
      event.type = SDL_EVENT_MOUSE_BUTTON_UP;
      SDL_PushEvent(&event);
      QTest::qWait(70);
    };
    auto open = [&] {
      click(14, 12);
      click(80, 381);
      for (auto* w : QApplication::topLevelWidgets())
        if (w->windowTitle() == "Display Settings" && w->isVisible())
          return qobject_cast<QDialog*>(w);
      return static_cast<QDialog*>(nullptr);
    };
    auto* dialog = open();
    QVERIFY(dialog);
    auto* enabled = dialog->findChild<QCheckBox*>();
    auto* buttons = dialog->findChild<QDialogButtonBox*>();
    QVERIFY(enabled && buttons);
    QVERIFY(!enabled->isChecked());
    enabled->setChecked(true);
    buttons->button(QDialogButtonBox::Cancel)->click();
    QVERIFY(saved.isEmpty());
    QCOMPARE(open(), dialog);
    QVERIFY(!enabled->isChecked());
    enabled->setChecked(true);
    buttons->button(QDialogButtonBox::Apply)->click();
    QVERIFY(saved["display"].toObject()["enabled"].toBool());
    QVERIFY(saved["display"].toObject()["preserveWhitePoint"].toBool());
    auto raw = pane.snapshot(), simulated = pane.snapshot(true);
    QCOMPARE(simulated.colorSpace(), QColorSpace(QColorSpace::SRgb));
    QCOMPARE(raw.size(), simulated.size());
    size_t radarDifferences = 0;
    for (int y = 0; y < raw.height(); ++y)
      for (int x = 0; x < raw.width(); ++x) {
        if (y < 24)
          QCOMPARE(simulated.pixel(x, y), raw.pixel(x, y));
        else if (simulated.pixel(x, y) != raw.pixel(x, y))
          ++radarDifferences;
      }
    QVERIFY(radarDifferences > 0);
    {
      Pane other("Independent display settings");
      auto baseline = other.snapshot(), untouched = other.snapshot(true);
      QVERIFY(baseline.sizeInBytes() == untouched.sizeInBytes());
      QVERIFY(std::equal(baseline.constBits(),
                         baseline.constBits() + baseline.sizeInBytes(),
                         untouched.constBits()));
      SDL_Event change{};
      change.type = SDL_EVENT_WINDOW_ICCPROF_CHANGED;
      change.window.windowID = id;
      QVERIFY(SDL_PushEvent(&change));
      QTest::qWait(70);
      QCOMPARE(pane.snapshot(true).pixelColor(0, 0),
               simulated.pixelColor(0, 0));
    }
    QCOMPARE(open(), dialog);
    auto* reference = dialog->findChildren<QComboBox*>().first();
    reference->setCurrentIndex(reference->findData("barco471fitted"));
    auto* ratio = dialog->findChild<QDoubleSpinBox*>("referenceContrast");
    QVERIFY(ratio);
    QCOMPARE(ratio->value(), 550.);
    ratio->setValue(400);
    buttons->button(QDialogButtonBox::Apply)->click();
    QCOMPARE(saved["display"].toObject()["contrastRatio"].toDouble(), 400.);
    QCOMPARE(saved["display"].toObject()["finiteBlack"].toBool(), true);
    const auto fittedImage = pane.snapshot(true);
    QVERIFY(fittedImage != simulated);
    QCOMPARE(fittedImage.copy(0, 0, raw.width(), 24),
             simulated.copy(0, 0, raw.width(), 24));
    QCOMPARE(open(), dialog);
    QCOMPARE(ratio->value(), 400.);
    reference->setCurrentIndex(reference->findData("barco471constrained"));
    buttons->button(QDialogButtonBox::Apply)->click();
    QCOMPARE(saved["display"].toObject()["reference"].toString(),
             "barco471constrained");
    QCOMPARE(open(), dialog);
    QCOMPARE(reference->currentData().toString(), "barco471constrained");
    QCOMPARE(ratio->value(), 400.);
    reference->setCurrentIndex(reference->findData("custom"));
    dialog->findChildren<QLineEdit*>().first()->setText(
        "/missing/reds-display-test.icc");
    buttons->button(QDialogButtonBox::Apply)->click();
    QVERIFY(dialog->isVisible());
    QCOMPARE(saved["display"].toObject()["reference"].toString(),
             "barco471constrained");
    // The same ICC opened as a custom reference has no simulated LCD floor.
    dialog->findChildren<QLineEdit*>().first()->setText(
        ":/resources/profiles/barco471fitted.icc");
    buttons->button(QDialogButtonBox::Apply)->click();
    QCOMPARE(saved["display"].toObject()["reference"].toString(), "custom");
    const auto customImage = pane.snapshot(true);
    QVERIFY(customImage != fittedImage);
    QCOMPARE(customImage.pixelColor(raw.width() - 2, raw.height() - 2),
             raw.pixelColor(raw.width() - 2, raw.height() - 2));
    QCOMPARE(open(), dialog);
    buttons->button(QDialogButtonBox::RestoreDefaults)->click();
    buttons->button(QDialogButtonBox::Apply)->click();
    QVERIFY(!saved["display"].toObject()["enabled"].toBool());
    QCOMPARE(open(), dialog);
    auto* spread = dialog->findChild<QCheckBox*>("opticalSpread");
    auto* coefficient = dialog->findChild<QDoubleSpinBox*>("spreadCoefficient");
    QVERIFY(spread && coefficient && !spread->isChecked());
    QCOMPARE(coefficient->value(), .005);
    QCOMPARE(coefficient->minimum(), 0.);
    QCOMPARE(coefficient->maximum(), .5);
    spread->setChecked(true);
    coefficient->setValue(.5);
    buttons->button(QDialogButtonBox::Apply)->click();
    QCOMPARE(saved["display"].toObject()["spreadCoefficient"].toDouble(), .5);
    QVERIFY(saved["display"].toObject()["opticalSpread"].toBool());
    const auto spreadImage = pane.snapshot(true);
    const auto plain = pane.snapshot();
    int logicalHeight;
    QVERIFY(
        SDL_GetWindowSize(SDL_GetWindowFromID(id), nullptr, &logicalHeight));
    const int chromeHeight = qRound(24. * plain.height() / logicalHeight);
    bool scopeChanged = false;
    for (int y = 0; y < plain.height(); ++y)
      for (int x = 0; x < plain.width(); ++x) {
        if (y < chromeHeight)
          QCOMPARE(spreadImage.pixel(x, y), plain.pixel(x, y));
        else if (spreadImage.pixel(x, y) != plain.pixel(x, y))
          scopeChanged = true;
      }
    QVERIFY(scopeChanged);
  }
  void itwsMenu() {
    if (!qEnvironmentVariableIsSet("STARS_TEST_PANE"))
      QSKIP("Requires native SDL GPU access");
    Pane pane("ITWS", nullptr, "N90/", "2A");
    QJsonObject saved;
    const auto save = [&](const QString& key, const QJsonValue& value) {
      saved.insert(key, value);
    };
    pane.configureMenu({}, save);
    int count = 0;
    auto** windows = SDL_GetWindows(&count);
    QCOMPARE(count, 1);
    auto* native = windows[0];
    SDL_free(windows);
    const auto id = SDL_GetWindowID(native);
    auto click = [&](float x, float y) {
      SDL_Event e{};
      e.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
      e.button.windowID = id;
      e.button.button = SDL_BUTTON_LEFT;
      e.button.x = x;
      e.button.y = y;
      SDL_PushEvent(&e);
      e.type = SDL_EVENT_MOUSE_BUTTON_UP;
      SDL_PushEvent(&e);
      QTest::qWait(80);
    };
    click(14, 12);
    const auto off = pane.snapshot();
    int w, h;
    QVERIFY(SDL_GetWindowSize(native, &w, &h));
    const double scale = double(off.width()) / w;
    const QRect mark(0, qRound(246 * scale), qRound(36 * scale),
                     qRound(30 * scale));
    click(80, 260);
    QVERIFY(pane.snapshot().copy(mark) != off.copy(mark));
#ifdef __APPLE__
    postNativeKey(native, SDLK_W, false, true);
#else
    SDL_Event key{};
    key.type = SDL_EVENT_KEY_DOWN;
    key.key.key = SDLK_W;
    key.key.windowID = id;
    key.key.mod = SDL_KMOD_ALT | SDL_KMOD_SHIFT;
    SDL_PushEvent(&key);
#endif
    QTest::qWait(80);
    QCOMPARE(pane.snapshot().copy(mark), off.copy(mark));
    const auto modeMarks = [&](const QImage& frame, int row) {
      return frame.copy(mark.translated(0, qRound((row + 1) * 30 * scale)));
    };
    click(80, 380);
    QVERIFY(modeMarks(pane.snapshot(), 3) != modeMarks(off, 3));
    for (int row : {1, 2, 0}) {
      click(80, 290 + 30 * row);
      const auto frame = pane.snapshot();
      for (int i = 0; i < 3; ++i)
        QCOMPARE(modeMarks(frame, i) == modeMarks(off, i),
                 (i == row) == (i == 0));
      QVERIFY(modeMarks(frame, 3) != modeMarks(off, 3));
    }
    click(80, 380);
    QCOMPARE(modeMarks(pane.snapshot(), 3), modeMarks(off, 3));
    click(80, 200);
    click(80, 230);
    click(80, 260);
    click(80, 320);
    click(80, 380);
    QCOMPARE(saved, (QJsonObject{{"hideAssignedAltitudes", true},
                                 {"taisLeaderDirection", true},
                                 {"itws", true},
                                 {"positionHz", 1},
                                 {"adsb", true}}));
    const auto settings = saved;
    pane.configureMenu({}, save);
    pane.configureMenu(settings, save);
    QTest::qWait(80);
    const auto restored = pane.snapshot();
    for (int row : {-3, -2, -1, 0, 1, 3})
      QVERIFY(modeMarks(restored, row) != modeMarks(off, row));
  }

  void displayControls() {
    if (!qEnvironmentVariableIsSet("STARS_TEST_PANE"))
      QSKIP("Requires native SDL GPU access");
    Pane pane("Display Controls");
    int count = 0;
    auto** windows = SDL_GetWindows(&count);
    QVERIFY(count == 1);
    auto* native = windows[0];
    SDL_free(windows);
    QVERIFY(SDL_SetWindowSize(native, 1600, 1000));
    QTest::qWait(100);
    int w, h;
    QVERIFY(SDL_GetWindowSize(native, &w, &h));
    const auto id = SDL_GetWindowID(native);
    const auto click = [&](float x, float y) {
      SDL_Event e{};
      e.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
      e.button.windowID = id;
      e.button.button = SDL_BUTTON_LEFT;
      e.button.x = x;
      e.button.y = y + 24;
      SDL_PushEvent(&e);
      e.type = SDL_EVENT_MOUSE_BUTTON_UP;
      SDL_PushEvent(&e);
      QTest::qWait(30);
    };
    const auto key = [&](SDL_Keycode code) {
#ifdef __APPLE__
      postNativeKey(native, code);
#else
      SDL_Event e{};
      e.type = SDL_EVENT_KEY_DOWN;
      e.key.windowID = id;
      e.key.key = code;
      if (code == SDLK_F8) e.key.mod = SDL_KMOD_CTRL;
      SDL_PushEvent(&e);
#endif
      QTest::qWait(30);
    };
    const auto initial = pane.snapshot();
    auto toggleDcb = [&] {
#ifdef __APPLE__
      postNativeKey(native, SDLK_F9);
#else
      SDL_Event e{};
      e.type = SDL_EVENT_KEY_DOWN;
      e.key.windowID = id;
      e.key.key = SDLK_F9;
      e.key.mod = SDL_KMOD_CTRL;
      SDL_PushEvent(&e);
#endif
      QTest::qWait(50);
    };
    toggleDcb();
    auto hidden = pane.snapshot();
    QVERIFY(hidden != initial);
#ifdef __APPLE__
    // When SDL pumps first it queues a key-down before delivering the same
    // press to AppKit. Recreate that order without racing the Qt event loop.
    const auto dualDispatch = [&](SDL_Keycode code) {
      SDL_Event event{};
      event.type = SDL_EVENT_KEY_DOWN;
      event.key.windowID = id;
      event.key.key = code;
      if (code == SDLK_F9) event.key.mod = SDL_KMOD_CTRL;
      QVERIFY(SDL_PushEvent(&event));
      postNativeKey(native, code, false, false, true);
      QTRY_VERIFY(!SDL_HasEvent(SDL_EVENT_KEY_DOWN));
    };
    postNativeKey(native, SDLK_F7, false, false, true);
    const auto multi = pane.snapshot();
    dualDispatch(SDLK_Q);
    QVERIFY(pane.snapshot() != multi);
    postNativeKey(native, SDLK_BACKSPACE, false, false, true);
    QCOMPARE(pane.snapshot(), multi);
    postNativeKey(native, SDLK_ESCAPE, false, false, true);
    dualDispatch(SDLK_F9);
    QVERIFY(pane.snapshot() != hidden);
    postNativeKey(native, SDLK_F9, false, false, true);
    QCOMPARE(pane.snapshot(), hidden);
#endif
    key(SDLK_END);
    const auto minMode = pane.snapshot();
    QVERIFY(minMode != hidden);
    key(SDLK_F12);
    const auto restrictionMode = pane.snapshot();
    QVERIFY(restrictionMode != minMode && restrictionMode != hidden);
    key(SDLK_ESCAPE);
    QCOMPARE(pane.snapshot(), hidden);
    key(SDLK_F11);
    const auto ca = pane.snapshot();
    QVERIFY(ca != hidden);
    key(SDLK_ESCAPE);
    key(SDLK_F8);
    QCOMPARE(pane.snapshot(), ca);
    key(SDLK_ESCAPE);
    key(SDLK_F7);
    key(SDLK_W);
    const auto prefix = pane.snapshot();
    key(SDLK_GRAVE);
    const auto delta = pane.snapshot();
    QVERIFY(delta != prefix);
#ifdef __APPLE__
    key(SDLK_BACKSPACE);
    QCOMPARE(pane.snapshot(), prefix);
    if (postGermanDeadGrave(native)) {
      QTRY_COMPARE(pane.snapshot(), delta);
      qInfo() << "Verified Shift+acute dead key in the radar preview";
    } else
      key(SDLK_GRAVE);
#endif
    key(SDLK_RETURN);
    const double historyScale = double(hidden.width()) / w;
    const QRect historyResponse(qRound(.05 * w * historyScale),
                                qRound((24 + .25 * (h - 24)) * historyScale),
                                qRound(130 * historyScale),
                                qRound(20 * historyScale));
    QVERIFY(pane.snapshot().copy(historyResponse) !=
            hidden.copy(historyResponse));
    QTRY_COMPARE_WITH_TIMEOUT(pane.snapshot(), hidden, 11000);
    key(SDLK_ASTERISK);
    key(SDLK_T);
    click(w / 2.f, 30);
    click(w / 2.f + 100, 200);  // First endpoint is in the former DCB strip.
    QVERIFY(pane.snapshot() != hidden);
    key(SDLK_ASTERISK);
    key(SDLK_T);
    key(SDLK_RETURN);
    QCOMPARE(pane.snapshot(), hidden);
    toggleDcb();
    QCOMPARE(pane.snapshot(), initial);
    click(11 * 72 + 36, 36);  // BRITE.
    const auto preview = [&] {
      const auto image = pane.snapshot();
      const double scale = image.width() / double(w);
      return image.copy(qRound(w * .05 * scale),
                        qRound((24 + (h - 24) * .25) * scale),
                        qRound(140 * scale), qRound(70 * scale));
    };
    const auto empty = preview();
    click(10 * 72 + 36, 54);  // BKC.
    const auto prompt = preview();
    QVERIFY(prompt != empty);
    key(SDLK_5);
    const auto echoed = preview();
    QVERIFY(echoed != prompt);
    key(SDLK_0);
    key(SDLK_RETURN);
    auto image = pane.snapshot();
    QCOMPARE(image.pixelColor(image.width() / 2, image.height() / 2),
             QColor(25, 25, 25));
    QCOMPARE(image.pixelColor(image.width() / 2, 1), QColor(20, 20, 20));
    click(12, -12);  // Burger button, above the scope.
    const auto anchored = [&] {
      auto frame = pane.snapshot();
      int width, height;
      SDL_GetWindowSize(native, &width, &height);
      const int x = qRound(20. * frame.width() / width);
      const int y = qRound(38. * frame.height() / height);
      return frame.pixelColor(x, y) == QColor(61, 61, 76) ||
             frame.pixelColor(x, y) == QColor(76, 79, 98);
    };
    QVERIFY(anchored());
    int oldX, oldY;
    SDL_GetWindowPosition(native, &oldX, &oldY);
    QVERIFY(SDL_SetWindowPosition(native, oldX + 42, oldY + 37));
    QVERIFY(SDL_SetWindowSize(native, 800, 620));
    QVERIFY(SDL_SyncWindow(native));
    QTest::qWait(60);
    QVERIFY(anchored());
    QVERIFY(SDL_SetWindowSize(native, 1600, 1000));
    QVERIFY(SDL_SetWindowPosition(native, oldX, oldY));
    QVERIFY(SDL_SyncWindow(native));
    QTest::qWait(60);
    QVERIFY(anchored());
    click(350, 44);
    auto settings = []() -> QDialog* {
      for (auto* w : QApplication::topLevelWidgets())
        if (w->isVisible() && w->objectName() == "adaptationSettings")
          return qobject_cast<QDialog*>(w);
      return nullptr;
    };
    QTRY_VERIFY(settings());
    auto* a = settings()->findChild<QPushButton*>("fontSetA");
    auto* b = settings()->findChild<QPushButton*>("fontSetB");
    QVERIFY(a && b && b->isChecked());
    const auto dcbPixels = [&] {
      auto frame = pane.snapshot();
      const double scale = frame.width() / double(w);
      return frame.copy(0, qRound(24 * scale), qRound(72 * scale),
                        qRound(72 * scale));
    };
    const auto original = dcbPixels();
    QTest::mouseClick(a, Qt::LeftButton);
    QVERIFY(a->isChecked());
    QVERIFY(dcbPixels() != original);
    QTest::mouseClick(b, Qt::LeftButton);
    QCOMPARE(dcbPixels(), original);
    QTest::mouseClick(a, Qt::LeftButton);
    auto* field = settings()->findChild<QLineEdit*>("bkcCeiling");
    QVERIFY(field);
    QCOMPARE(field->text(), "50, 50, 50");
    auto* save = settings()->findChild<QDialogButtonBox*>()->button(
        QDialogButtonBox::Save);
    field->setText("256, 0, 0");
    QVERIFY(save->isEnabled());
    field->setText("80, 40, 20");
    QVERIFY(save->isEnabled());
    // RANGE, the sampled leftmost button, is disabled while BRITE is open.
    settings()
        ->findChild<QLineEdit*>("rgbDCBDisabledText")
        ->setText("255, 0, 255");
    QTest::mouseClick(save, Qt::LeftButton);
    const auto editedBar = dcbPixels();
    bool magentaText = false;
    for (int y = 0; y < editedBar.height(); ++y)
      for (int x = 0; x < editedBar.width(); ++x)
        if (editedBar.pixelColor(x, y) == QColor(255, 0, 255))
          magentaText = true;
    QVERIFY(magentaText);
    auto tinted = pane.snapshot();
    QCOMPARE(tinted.pixelColor(tinted.width() / 2, tinted.height() / 2),
             QColor(40, 20, 10));
#ifdef __APPLE__
    postNativeKey(native, SDLK_A, true);
#else
    SDL_Event shortcut{};
    shortcut.type = SDL_EVENT_KEY_DOWN;
    shortcut.key.windowID = id;
    shortcut.key.key = SDLK_A;
    shortcut.key.mod = SDL_KMOD_CTRL | SDL_KMOD_SHIFT;
    SDL_PushEvent(&shortcut);
#endif
    QTest::qWait(60);
    QVERIFY(!settings());
    click(14, -12);
    const auto checkedMenu = pane.snapshot();
    click(80, 177);  // Hide Assigned Altitudes, in pane coordinates below the
                     // title bar.
    click(14, -12);
    const auto uncheckedMenu = pane.snapshot();
    const double menuScale = double(uncheckedMenu.width()) / w;
    const QRect checkmark(0, qRound(186 * menuScale), qRound(36 * menuScale),
                          qRound(30 * menuScale));
    QVERIFY(checkedMenu.copy(checkmark) != uncheckedMenu.copy(checkmark));
    click(80, 207);  // Enable TAIS-derived leader directions.
    click(14, -12);
    const auto leaderMenu = pane.snapshot();
    const QRect leaderMark = checkmark.translated(0, qRound(30 * menuScale));
    QVERIFY(leaderMenu.copy(leaderMark) != uncheckedMenu.copy(leaderMark));
#ifdef __APPLE__
    postNativeKey(native, SDLK_L, true);
#else
    shortcut.key.key = SDLK_L;
    SDL_PushEvent(&shortcut);
#endif
    QTest::qWait(60);
    click(14, -12);
    QCOMPARE(pane.snapshot().copy(leaderMark), uncheckedMenu.copy(leaderMark));
#ifdef __APPLE__
    postNativeKey(native, SDLK_S, true);
#else
    shortcut.key.key = SDLK_S;
    SDL_PushEvent(&shortcut);
#endif
    QTRY_VERIFY(settings());
    QCOMPARE(settings()->findChild<QLineEdit*>("bkcCeiling")->text(),
             "80, 40, 20");
    const auto dialogSize = settings()->size();
    const auto searchRect =
        settings()->findChild<QLineEdit*>("adaptationSearch")->geometry();
    settings()->reject();
    pane.raise();
    const auto communications = []() -> QDialog* {
      for (auto* widget : QApplication::topLevelWidgets())
        if (widget->isVisible() && widget->objectName() == "communications")
          return qobject_cast<QDialog*>(widget);
      return nullptr;
    };
    click(14, -12);
#ifdef __APPLE__
    click(80, 460);
#else
    click(80, 430);  // No USB keyboard row.
#endif
    QTRY_VERIFY(communications());
    QCOMPARE(communications()->windowTitle(), QString("ATC Communications"));
    QCOMPARE(communications()->size(), dialogSize);
    auto* search =
        communications()->findChild<QLineEdit*>("communicationsSearch");
    QVERIFY(search);
    QCOMPARE(search->geometry(), searchRect);
    communications()->reject();
    pane.raise();
#ifdef __APPLE__
    postNativeKey(native, SDLK_R, true);
#else
    shortcut.key.key = SDLK_R;
    SDL_PushEvent(&shortcut);
#endif
    QTRY_VERIFY(communications());
    communications()->reject();
    pane.raise();
    click(10 * 72 + 36, 54);
    key(SDLK_0);
    key(SDLK_RETURN);
    key(SDLK_ESCAPE);  // Close BRITE before opening CHAR SIZE.
    const auto mainBar = pane.snapshot();
    const double dpi = mainBar.width() / double(w);
    QCOMPARE(mainBar.pixelColor(qRound(10 * dpi), qRound(34 * dpi)),
             QColor(0, 26, 0));
    click(13 * 72 + 36, 36);  // CHAR SIZE.
    auto before = pane.snapshot();
    click(16 * 72 + 36, 36);
    key(SDLK_2);
    key(SDLK_RETURN);
    auto after = pane.snapshot();
    const int dcbBottom = qRound(96. * after.height() / h);
    QVERIFY(after.copy(0, 0, after.width(), dcbBottom) !=
            before.copy(0, 0, before.width(), dcbBottom));
    QCOMPARE(
        after.copy(0, dcbBottom, after.width(), after.height() - dcbBottom),
        before.copy(0, dcbBottom, before.width(), before.height() - dcbBottom));
  }
  void playbackBounds() {
    const qint64 now = 1900000000;
    Playback clock;
    QVERIFY(!clock.selected());
    QVERIFY(!clock.canSeek(10, now));
    const auto first = Playback::earliest(now), last = Playback::latest(now);
    clock.select(first + 9, now);
    QVERIFY(clock.selected());
    QVERIFY(clock.loading());
    QCOMPARE(clock.position(now), first + 9);
    clock.dataReady();
    clock.seek(-10, now);
    QCOMPARE(clock.position(now), first + 9);
    clock.select(first + 10, now);
    QVERIFY(clock.loading());
    QVERIFY(!clock.canSeek(10, now));
    clock.seek(10, now);
    clock.toggle(now);
    QCOMPARE(clock.position(now), first + 10);
    QVERIFY(!clock.playing());
    clock.dataReady();
    QVERIFY(!clock.loading());
    clock.seek(-10, now);
    QCOMPARE(clock.position(now), first);
    clock.select(last - 9, now);
    clock.dataReady();
    clock.seek(10, now);
    QCOMPARE(clock.position(now), last - 9);
    clock.select(last - 10, now);
    clock.dataReady();
    clock.seek(10, now);
    QCOMPARE(clock.position(now), last);
    clock.toggle(now);
    QVERIFY(clock.playing());
    QTest::qWait(1100);
    QCOMPARE(clock.position(now + 1), last + 1);
    clock.toggle(now + 1);
    QCOMPARE(clock.position(now + 2), last + 1);
  }
  void targetRecording() {
    const auto instant = QDateTime::fromString(
        qEnvironmentVariable("STARS_TEST_N90_TARGETS"), Qt::ISODate);
    if (!instant.isValid())
      QSKIP("Requires an N90 recording and native GPU access");
    const bool checkFusion = qEnvironmentVariableIsSet("STARS_TEST_FUSION");
    const auto previousProxy = QNetworkProxy::applicationProxy();
    if (checkFusion) {
      QVERIFY2(!qEnvironmentVariableIsEmpty("STARS_TAIS_DIR"),
               "Fusion recording test requires a local archive");
      // Exercise the real radar window without contacting external weather
      // services.
      QNetworkProxy::setApplicationProxy(
          QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", 1));
    }
    const auto restoreProxy = qScopeGuard([&] {
      if (checkFusion) QNetworkProxy::setApplicationProxy(previousProxy);
    });
    const bool checkCones =
        qEnvironmentVariableIsSet("STARS_TEST_N90_ATPA_PIXELS");
    const auto position =
        qEnvironmentVariable("STARS_TEST_N90_POSITION",
                             checkCones ? "N90/01GAPSXTAKVHXQSEHCB6QSFJGF"
                                        : "N90/01GAPRBNAPPGWEK485DD8XJT4Q");
    Pane pane(
        "N90 Traffic", nullptr, position,
        qEnvironmentVariable("STARS_TEST_N90_TCP", checkCones ? "4U" : "1D"));
    if (checkCones) {
      const QColor color(250, 25, 240);
      pane.setAdaptation({{"TerminalProximityAlert", color},
                          {"ATPAWarning", color},
                          {"ATPAAlert", color}},
                         {});
    }
    int count = 0;
    auto** windows = SDL_GetWindows(&count);
    QCOMPARE(count, 1);
    const auto id = SDL_GetWindowID(windows[0]);
    int width, height;
    SDL_GetWindowSize(windows[0], &width, &height);
    SDL_free(windows);
    const auto click = [&](int x, int y) {
      SDL_Event e{};
      e.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
      e.button.windowID = id;
      e.button.button = SDL_BUTTON_LEFT;
      e.button.x = x;
      e.button.y = y;
      SDL_PushEvent(&e);
      e.type = SDL_EVENT_MOUSE_BUTTON_UP;
      SDL_PushEvent(&e);
      QTest::qWait(40);
    };
    click(70, 12);
    QDialog* dialog = nullptr;
    for (auto* widget : QApplication::topLevelWidgets())
      if (widget->isVisible() && widget->windowTitle() == "Play Recording")
        dialog = qobject_cast<QDialog*>(widget);
    QVERIFY(dialog);
    auto* edit = dialog->findChild<QDateTimeEdit*>();
    edit->setDateTime(instant);
    QCOMPARE(edit->dateTime(), instant);
    QElapsedTimer timer;
    timer.start();
    dialog->findChild<QDialogButtonBox*>()
        ->button(QDialogButtonBox::Ok)
        ->click();
    const auto pixels = [&](QColor expected) {
      const auto frame = pane.snapshot();
      int hits = 0;
      for (int y = 100 * frame.height() / height; y < frame.height(); ++y)
        for (int x = 0; x < frame.width(); ++x) {
          const auto color = frame.pixel(x, y);
          if (qRed(color) == expected.red() &&
              qGreen(color) == expected.green() &&
              qBlue(color) == expected.blue())
            ++hits;
        }
      return hits;
    };
    QTRY_VERIFY_WITH_TIMEOUT(pixels(QColor(24, 96, 204)) > 100, 60000);
    qInfo() << "Start confirmation to target pixels (ms)" << timer.elapsed();
    QCOMPARE(pixels(QColor(18, 48, 120)), 0);
    QTRY_VERIFY_WITH_TIMEOUT(pane.traffic().ready(), 60000);
    if (checkFusion) {
      // N90 has ITWS, followed by the three historical position rows.
      const auto mode = [&](int row) {
        click(14, 12);
        click(80, 290 + row * 30);
        click(14, 12);
      };
      for (int row : {1, 2}) {
        mode(row);
        QTRY_VERIFY_WITH_TIMEOUT(pixels(QColor(18, 48, 120)) > 100, 30000);
      }
      if (!qEnvironmentVariableIsEmpty("STARS_ADSB_OFFLINE_CACHE")) {
        QVERIFY(qEnvironmentVariableIntValue("STARS_ADSB_OFFLINE") != 0);
        // Compare the target-colored pixels below the menu in a frozen frame.
        const auto mask = [&] {
          const auto frame = pane.snapshot();
          QByteArray result;
          for (int y = 420 * frame.height() / height; y < frame.height(); ++y)
            for (int x = 0; x < frame.width(); ++x)
              if ((frame.pixel(x, y) & 0xffffff) == 0x1860cc) {
                const int pixel = y * frame.width() + x;
                result.append(reinterpret_cast<const char*>(&pixel),
                              sizeof(pixel));
              }
          return result;
        };
        for (int row : {1, 2}) {
          mode(row);
          const auto baseline = mask();
          QVERIFY(!baseline.isEmpty());
          mode(3);
          QTRY_VERIFY_WITH_TIMEOUT(mask() != baseline, 30000);
          mode(3);
          QTRY_COMPARE(mask(), baseline);
        }
      }
      mode(0);
      QTRY_COMPARE(pixels(QColor(18, 48, 120)), 0);
      mode(2);
    }
    if (checkCones) {
      const auto command = [&](std::initializer_list<SDL_Keycode> keys) {
        for (auto key : keys) {
#ifdef __APPLE__
          postNativeKey(SDL_GetWindowFromID(id),
                        key == SDLK_KP_MULTIPLY ? SDLK_ASTERISK : key);
#else
          SDL_Event e{};
          e.type = SDL_EVENT_KEY_DOWN;
          e.key.windowID = id;
          e.key.key = key;
          SDL_PushEvent(&e);
#endif
        }
        QTest::qWait(60);
      };
      const QColor cone(100, 10, 96);  // BRITE LINES 40.
      command({SDLK_KP_MULTIPLY, SDLK_B, SDLK_E, SDLK_RETURN});
      QTRY_VERIFY(pixels(cone) > 10);
      command({SDLK_KP_MULTIPLY, SDLK_B, SDLK_I, SDLK_RETURN});
      command({SDLK_KP_MULTIPLY, SDLK_A, SDLK_I, SDLK_RETURN});
      QTRY_COMPARE(pixels(cone), 0);
    }
    QSignalSpy playing(&pane, &Pane::playRequested);
    QTRY_VERIFY_WITH_TIMEOUT(([&] {
                               if (playing.isEmpty()) click(70, 12);
                               return playing.count() == 1;
                             })(),
                             62000);
    QTRY_VERIFY_WITH_TIMEOUT(pixels(QColor(18, 48, 120)) > 100, 15000);
    const auto path = qEnvironmentVariable("STARS_PANE_SCREENSHOT");
    if (!path.isEmpty()) QVERIFY(pane.snapshot().save(path));
  }

  void weatherRecording() {
    // Set to a rainy UTC instant at Northern California Approach within
    // playback retention.
    const auto instant = QDateTime::fromString(
        qEnvironmentVariable("STARS_TEST_NCT_WEATHER"), Qt::ISODate);
    if (!instant.isValid())
      QSKIP("Requires a recent NCT observation and native GPU access");
    Pane pane("Weather", nullptr, "NCT/01GEARKA5AXWYEZJQVVG4548RM");
    int count = 0;
    auto** windows = SDL_GetWindows(&count);
    QCOMPARE(count, 1);
    const auto id = SDL_GetWindowID(windows[0]);
    int width, height;
    SDL_GetWindowSize(windows[0], &width, &height);
    SDL_free(windows);
    auto click = [&](QPointF pos) {
      SDL_Event event{};
      event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
      event.button.windowID = id;
      event.button.button = SDL_BUTTON_LEFT;
      event.button.x = pos.x();
      event.button.y = pos.y();
      SDL_PushEvent(&event);
      event.type = SDL_EVENT_MOUSE_BUTTON_UP;
      SDL_PushEvent(&event);
      QTest::qWait(40);
    };
    click({14, 12});
    click({80, 141});
    QDialog* dialog = nullptr;
    for (auto* widget : QApplication::topLevelWidgets())
      if (widget->isVisible() && widget->windowTitle() == "Play Recording")
        dialog = qobject_cast<QDialog*>(widget);
    QVERIFY(dialog);
    auto* input = dialog->findChild<QDateTimeEdit*>();
    QVERIFY(input->minimumDateTime() <= instant &&
            instant <= input->maximumDateTime());
    input->setDateTime(instant);
    auto weatherPixels = [&] {
      auto image = pane.snapshot();
      int pixels = 0;
      for (int y = 96 * image.height() / height + 1; y < image.height(); ++y) {
        auto row = image.constScanLine(y);
        for (int x = 0; x < image.width(); ++x) {
          const auto* c =
              row + x * 4;  // RGBA8888; default WX brightness is 30%.
          if ((c[0] == 11 && c[1] == 23 && c[2] == 23) ||
              (c[0] == 30 && c[1] == 30 && c[2] == 15))
            ++pixels;
        }
      }
      return pixels;
    };
    QCOMPARE(weatherPixels(), 0);
    QElapsedTimer elapsed;
    elapsed.start();
    dialog->findChild<QDialogButtonBox*>()
        ->button(QDialogButtonBox::Ok)
        ->click();
    QTRY_VERIFY_WITH_TIMEOUT(weatherPixels() > 100, 60000);
    qInfo() << "Time selection to visible NCT weather (ms)"
            << elapsed.elapsed();
    stars::Dcb dcb;
    const auto buttons = dcb.layout(width);
    int available = 0;
    auto picture = pane.snapshot();
    for (const auto& button : buttons)
      if (button.weatherLevel) {
        const auto location = button.rect.center() + QPointF(0, 24);
        auto point = (button.rect.topLeft() + QPointF(6, 30)) *
                     double(picture.width()) / width;
        if (picture.pixelColor(point.toPoint()) == QColor(70, 70, 97))
          ++available;
        click(location);
      }
    QVERIFY(available > 0);
    QCOMPARE(weatherPixels(), 0);
  }

  void switchProfileHover() {
    if (!qEnvironmentVariableIsSet("STARS_TEST_PANE"))
      QSKIP("Requires native SDL GPU access");
    QTemporaryDir directory;
    const auto path = directory.filePath("profiles.json");
    ProfileStore store(path);
    for (int i = 0; i < 5; ++i)
      store.create({{},
                    QString("Profile %1").arg(i),
                    "TCW",
                    "ZNY",
                    "N90",
                    "N90/01GAPSKE7VB3ZEB57HJRA0VH8D",
                    {},
                    "2A"});
    ProfileWindow window(nullptr, path);
    window.show();
    auto* list = window.findChild<QListWidget*>("profiles");
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    list->itemDoubleClicked(list->item(0));
    QVERIFY(window.findChild<Pane*>());
    int count = 0;
    auto** open = SDL_GetWindows(&count);
    const auto id = count == 1 ? SDL_GetWindowID(open[0]) : 0;
    SDL_free(open);
    QVERIFY(id);
    QTest::qWait(100);
    // Simulate missed leave events while the SDL window owns the pointer.
    auto* penultimate = list->itemWidget(list->item(3));
    auto* last = list->itemWidget(list->item(4));
    auto* edit = penultimate->findChild<QPushButton*>("renameProfile");
    for (auto* widget : {penultimate, last, static_cast<QWidget*>(edit)})
      widget->setAttribute(Qt::WA_UnderMouse);
#ifdef __APPLE__
    postNativeKey(SDL_GetWindowFromID(id), SDLK_P, true);
#else
    SDL_Event event{};
    event.type = SDL_EVENT_KEY_DOWN;
    event.key.windowID = id;
    event.key.key = SDLK_P;
    event.key.mod = SDL_KMOD_CTRL | SDL_KMOD_SHIFT;
    QVERIFY(SDL_PushEvent(&event));
#endif
    QTRY_VERIFY(!window.findChild<Pane*>());
    QVERIFY(list->isVisible());
    QVERIFY(!(penultimate->underMouse() && last->underMouse()));
    QVERIFY(!edit->underMouse() ||
            edit->rect().contains(edit->mapFromGlobal(QCursor::pos())));
  }
  void openRadarPane() {
    if (!qEnvironmentVariableIsSet("STARS_TEST_PANE"))
      QSKIP("Requires native SDL GPU access");
    QTemporaryDir directory;
    const auto archiveDir = directory.filePath("archive");
    const auto oldArchive = qgetenv("STARS_TAIS_DIR");
    const auto restoreArchive = qScopeGuard([oldArchive] {
      if (oldArchive.isNull())
        qunsetenv("STARS_TAIS_DIR");
      else
        qputenv("STARS_TAIS_DIR", oldArchive);
    });
    qputenv("STARS_TAIS_DIR", archiveDir.toUtf8());
    ProfileStore store(directory.filePath("profiles.json"));
    store.create({{},
                  "New York",
                  "TCW",
                  "ZNY",
                  "N90",
                  "N90/01GAPSKE7VB3ZEB57HJRA0VH8D",
                  {},
                  "2A"});
    ProfileWindow window(nullptr, directory.filePath("profiles.json"));
    window.show();
    auto* list = window.findChild<QListWidget*>("profiles");
    QTest::qWait(50);
    auto point = list->visualItemRect(list->item(0)).center();
    QTest::mouseClick(window.findChild<QLabel*>("profileName"), Qt::LeftButton);
    QVERIFY(window.findChildren<Pane*>().isEmpty());
    QTest::mouseDClick(window.findChild<QLabel*>("profileName"),
                       Qt::LeftButton);
    QTRY_COMPARE(window.findChildren<Pane*>().size(), 1);
    auto* pane = window.findChild<Pane*>();
    QCOMPARE(pane->title(), QString("New York - 2A @ N90/ZNY (132.40)"));
    QTest::qWait(100);
    auto image = pane->snapshot();
    QVERIFY(!image.isNull());
    QCOMPARE(image.pixelColor(image.width() / 2, image.height() / 2),
             QColor(0, 0, 0));
    QCOMPARE(image.pixelColor(image.width() / 2, 1), QColor(20, 20, 20));
    const auto path = qEnvironmentVariable("STARS_PANE_SCREENSHOT");
    if (!path.isEmpty()) QVERIFY(image.save(path));
    QTest::mouseDClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, point);
    QCOMPARE(window.findChildren<Pane*>().size(), 1);
    int count = 0;
    auto** windows = SDL_GetWindows(&count);
    QVERIFY(count > 0);
    int w, h;
    SDL_GetWindowSize(windows[0], &w, &h);
    int minWidth, minHeight;
    QVERIFY(SDL_GetWindowMinimumSize(windows[0], &minWidth, &minHeight));
    SDL_Rect area{};
    QVERIFY(
        SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(windows[0]), &area));
    int x, y;
    QVERIFY(SDL_GetWindowPosition(windows[0], &x, &y));
    QVERIFY(x >= area.x && x + w <= area.x + area.w);
    QVERIFY(y >= area.y && y + h <= area.y + area.h);
    QCOMPARE(minWidth, std::min(22 * 72, area.w));
    QVERIFY(w >= minWidth);
    QCOMPARE(h, std::min(w + 24, area.h));
    auto id = SDL_GetWindowID(windows[0]);
    SDL_free(windows);
    const auto clickDcb = [&](float x, float y) {
      SDL_Event click{};
      click.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
      click.button.windowID = id;
      click.button.button = SDL_BUTTON_LEFT;
      click.button.x = x;
      click.button.y = y;
      SDL_PushEvent(&click);
      click.type = SDL_EVENT_MOUSE_BUTTON_UP;
      SDL_PushEvent(&click);
      QTest::qWait(50);
    };
    const double scale = double(image.width()) / w;
    auto recordingDialog = []() -> QDialog* {
      for (auto* w : QApplication::topLevelWidgets())
        if (w->isVisible() && w->windowTitle() == "Play Recording")
          return qobject_cast<QDialog*>(w);
      return nullptr;
    };
#ifdef __APPLE__
    postNativeShift(SDL_GetWindowFromID(id), false);
    QTRY_VERIFY(recordingDialog());
    recordingDialog()->reject();
    postNativeKey(SDL_GetWindowFromID(id), SDLK_S, true, true);
#else
    SDL_Event shortcut{};
    shortcut.type = SDL_EVENT_KEY_DOWN;
    shortcut.key.windowID = id;
    shortcut.key.key = SDLK_S;
    shortcut.key.mod = SDL_KMOD_CTRL | SDL_KMOD_ALT;
    SDL_PushEvent(&shortcut);
#endif
    QTRY_VERIFY(recordingDialog());
    recordingDialog()->reject();
    clickDcb(14, 12);
    SDL_Event hoverRow{};
    hoverRow.type = SDL_EVENT_MOUSE_MOTION;
    hoverRow.motion.windowID = id;
    hoverRow.motion.x = 80;
    hoverRow.motion.y = 141;
    QVERIFY(SDL_PushEvent(&hoverRow));
    QTest::qWait(50);
    const auto popup = pane->snapshot();
    if (!path.isEmpty())
      QVERIFY(popup.copy(0, 0, qRound(395 * scale), qRound(186 * scale))
                  .save(path + ".menu.png"));
    QCOMPARE(popup.pixelColor(qRound(2 * scale), qRound(125 * scale)),
             QColor(61, 61, 76));
    QCOMPARE(popup.pixelColor(qRound(2 * scale), qRound(126 * scale)),
             QColor(76, 79, 98));
    // Section headings and the gap consume the click without activating a row.
    clickDcb(198, 37);
    clickDcb(100, 90);
    clickDcb(198, 110);
    QVERIFY(!recordingDialog());
    clickDcb(80, 141);
    QTRY_VERIFY(recordingDialog());
    auto* edit = recordingDialog()->findChild<QDateTimeEdit*>();
    QVERIFY(edit);
    QCOMPARE(edit->dateTime().offsetFromUtc(), 0);
    const auto now = QDateTime::currentSecsSinceEpoch();
    QCOMPARE(edit->displayFormat(), "yyyy-MM-dd HH:mm");
    const auto first = edit->minimumDateTime(), last = edit->maximumDateTime();
    QCOMPARE(first.time().second(), 0);
    QCOMPARE(last.time().second(), 0);
    QVERIFY(std::abs(first.toSecsSinceEpoch() - Playback::earliest(now)) <= 60);
    QVERIFY(std::abs(last.toSecsSinceEpoch() - Playback::latest(now)) <= 60);
    edit->setDateTime(first);
    edit->setSelectedSection(QDateTimeEdit::MinuteSection);
    QTest::qWait(1150);
    QCOMPARE(edit->minimumDateTime(), first);
    QCOMPARE(edit->maximumDateTime(), last);
    QCOMPARE(edit->dateTime(), first);
    const auto later = first.addSecs(3600);
    edit->setSelectedSection(QDateTimeEdit::HourSection);
    if (first.date() == later.date()) {
      QTest::keyClicks(edit, later.toString("HH"));
      edit->interpretText();
      QCOMPARE(edit->dateTime(), later);
    }
    edit->setDateTime(edit->maximumDateTime().addSecs(-60));
    const auto selected = edit->dateTime().toUTC();
    recordingDialog()
        ->findChild<QDialogButtonBox*>()
        ->button(QDialogButtonBox::Ok)
        ->click();
    QTRY_VERIFY(!recordingDialog());
    QSignalSpy play(pane, &Pane::playRequested);
    QSignalSpy seek(pane, &Pane::seekRequested);
    auto glyphPeak = [&](const QImage& frame, int slot) {
      int peak = 0;
      for (int y = qRound(3 * scale); y < qRound(22 * scale); ++y)
        for (int x = qRound((slot * 28 + 4) * scale);
             x < qRound((slot * 28 + 24) * scale); ++x)
          peak = std::max(peak, frame.pixelColor(x, y).red());
      return peak;
    };
    const auto font = stars::loadFont();
    const QRect clockArea(
        qRound(w * .05 * scale),
        qRound((24 + (h - 24) * .1 + 10 + font.lineHeight) * scale),
        qRound(7 * font.charSize().x * scale), qRound(font.lineHeight * scale));
    const auto loading = pane->snapshot();
    QVERIFY(loading.copy(clockArea) != image.copy(clockArea));
    for (int slot = 1; slot <= 3; ++slot) {
      const auto peak = glyphPeak(loading, slot);
      QVERIFY(peak > 20 && peak <= QColor(Qt::gray).red());
      SDL_Event blocked{};
      blocked.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
      blocked.button.windowID = id;
      blocked.button.button = SDL_BUTTON_LEFT;
      blocked.button.x = slot * 28 + 14;
      blocked.button.y = 12;
      QVERIFY(SDL_PushEvent(&blocked));
      blocked.type = SDL_EVENT_MOUSE_BUTTON_UP;
      QVERIFY(SDL_PushEvent(&blocked));
    }
    // The missing local archive is a read failure, not a successfully loaded
    // gap.
    QTRY_VERIFY(!pane->traffic().error().isEmpty());
    QVERIFY(!pane->traffic().ready());
    QVERIFY(glyphPeak(pane->snapshot(), 2) <= QColor(Qt::gray).red());
    const auto second = selected.toSecsSinceEpoch();
    const auto windowStart =
        QDateTime::fromSecsSinceEpoch(second - second % 300, Qt::UTC);
    const auto prefix =
        archiveDir + "/tais/v1/N90/" + windowStart.toString("yyyy/MM/dd/HH/");
    QVERIFY(QDir().mkpath(prefix));
    QFile part(prefix + windowStart.toString("HHmm") +
               "-00000000-0000-0000-0000-000000000001.jsonl.zst");
    QVERIFY(part.open(QIODevice::WriteOnly));
    const auto line =
        QJsonDocument(
            QJsonObject{{"version", 1},
                        {"facility", "N90"},
                        {"receivedAt", selected.toString(Qt::ISODate)},
                        {"sequence", 1},
                        {"writer", "ui-test"},
                        {"queue", "test"},
                        {"encoding", "text"},
                        {"body", "<Track/>"}})
            .toJson(QJsonDocument::Compact) +
        '\n';
    QByteArray encoded(ZSTD_compressBound(line.size()), Qt::Uninitialized);
    auto bytes = ZSTD_compress(encoded.data(), encoded.size(), line.data(),
                               line.size(), 1);
    QVERIFY(!ZSTD_isError(bytes));
    QCOMPARE(part.write(encoded.constData(), bytes), qint64(bytes));
    part.close();
    QTRY_VERIFY_WITH_TIMEOUT(pane->traffic().ready(), 9000);
    const auto traffic = pane->traffic().between(second * 1000000000,
                                                 (second + 180) * 1000000000);
    QVERIFY(traffic && traffic->size() == 1);
    QCOMPARE(traffic->first().body, "<Track/>");
    QTRY_VERIFY_WITH_TIMEOUT(
        glyphPeak(pane->snapshot(), 2) > QColor(Qt::gray).red(), 62000);
    QCOMPARE(play.size(), 0);
    QCOMPARE(seek.size(), 0);
    for (int slot = 1; slot <= 3; ++slot) {
      const int left = slot * 28;
      SDL_Event move{};
      move.type = SDL_EVENT_MOUSE_MOTION;
      move.motion.windowID = id;
      move.motion.x = left + 14;
      move.motion.y = 12;
      QVERIFY(SDL_PushEvent(&move));
      QTest::qWait(50);
      const auto frame = pane->snapshot();
      QCOMPARE(frame.pixelColor(qRound((left + 1) * scale), qRound(2 * scale)),
               QColor(37, 37, 37));
      bool glyph = false;
      for (int y = qRound(3 * scale); y < qRound(22 * scale); ++y)
        for (int x = qRound((left + 4) * scale);
             x < qRound((left + 24) * scale); ++x)
          if (frame.pixelColor(x, y).red() > 128) glyph = true;
      QVERIFY(glyph);
      clickDcb(left + 14, 12);
    }
    QCOMPARE(play.size(), 1);
    const auto running = pane->snapshot().copy(clockArea);
    QVERIFY(running != image.copy(clockArea));
    QTRY_VERIFY_WITH_TIMEOUT(pane->snapshot().copy(clockArea) != running, 2000);
#ifdef __APPLE__
    postNativeShift(SDL_GetWindowFromID(id), false);
    QTRY_COMPARE(play.size(), 2);
    postNativeShift(SDL_GetWindowFromID(id), true);
    QTRY_COMPARE(play.size(), 3);
    postNativeShift(SDL_GetWindowFromID(id), true);
    QTRY_COMPARE(play.size(), 4);
#else
    clickDcb(70, 12);
#endif
    const auto stopped = pane->snapshot().copy(clockArea);
    QTest::qWait(1050);
    QCOMPARE(pane->snapshot().copy(clockArea), stopped);
    QCOMPARE(seek.size(), 2);
    QCOMPARE(seek[0][0].toInt(), -10);
    QCOMPARE(seek[1][0].toInt(), 10);
    clickDcb(42, 12);
    QVERIFY(pane->snapshot().copy(clockArea) != stopped);
    clickDcb(98, 12);
    QCOMPARE(pane->snapshot().copy(clockArea), stopped);
    clickDcb(324, 60);  // MAPS opens on mouse-down; the main bar is disabled.
    auto maps = pane->snapshot();
    QCOMPARE(maps.pixelColor(int(10 * scale), int(34 * scale)),
             QColor(0, 13, 0));
    clickDcb(396, 42);  // DONE returns to the main bar.
    auto main = pane->snapshot();
    QCOMPARE(main.pixelColor(int(10 * scale), int(34 * scale)),
             QColor(0, 26, 0));
    clickDcb(396, 42);  // Main map 221: real N90 geometry.
    clickDcb(468, 42);  // Main map 831: coastline.
    auto mapped = pane->snapshot();
    int mapPixels = 0;
    for (int y = int(96 * scale); y < mapped.height(); ++y)
      for (int x = 0; x < mapped.width(); ++x)
        if (mapped.pixel(x, y) != main.pixel(x, y)) ++mapPixels;
    QVERIFY2(
        mapPixels > 500,
        "Selecting a map must render actual geographic lines below the DCB");
    SDL_Event wheel{};
    wheel.type = SDL_EVENT_MOUSE_WHEEL;
    wheel.wheel.windowID = id;
    wheel.wheel.y = -100;
    wheel.wheel.mouse_x = w / 2.f;
    wheel.wheel.mouse_y = h / 2.f;
    QVERIFY(SDL_PushEvent(&wheel));
    QTest::qWait(50);
    auto zoomed = pane->snapshot();
    QVERIFY(zoomed != mapped);
    SDL_Event drag{};
    drag.type = SDL_EVENT_MOUSE_MOTION;
    drag.motion.windowID = id;
    drag.motion.state = SDL_BUTTON_RMASK;
    drag.motion.x = w / 2.f + 40;
    drag.motion.y = h / 2.f + 20;
    drag.motion.xrel = 40;
    drag.motion.yrel = 20;
    QVERIFY(SDL_PushEvent(&drag));
    QTest::qWait(50);
    auto panned = pane->snapshot();
    QVERIFY(panned != zoomed);
    if (!path.isEmpty()) QVERIFY(panned.save(path));
    // Capture a map-free reference at the same pan, zoom, and playback time.
    // Historical weather and the range rings move with the projection.
    clickDcb(396, 42);
    clickDcb(468, 42);
    const auto withoutMaps = pane->snapshot();
    clickDcb(396, 42);
    clickDcb(468, 42);
    clickDcb(324, 60);  // MAPS -> CLR ALL removes geometry.
    SDL_Event scroll{};
    scroll.type = SDL_EVENT_MOUSE_WHEEL;
    scroll.wheel.windowID = id;
    scroll.wheel.mouse_x = 300;
    scroll.wheel.mouse_y = 50;
    const int offset = std::max(0, 22 * 72 - w);
    auto scrollToEdge = [&](int direction) {
      scroll.wheel.y = direction;
      for (int i = 0; i < offset; i += 72) SDL_PushEvent(&scroll);
      QTest::qWait(50);
    };
    scrollToEdge(1);
    clickDcb(21 * 72 + 36 - offset, 78);  // CURRENT in the last column.
    auto listed = pane->snapshot();
    int green = 0;
    for (int y = listed.height() / 2; y < listed.height(); ++y)
      for (int x = int(listed.width() * .85); x < listed.width(); ++x) {
        const auto color = listed.pixelColor(x, y);
        if (color.green() > color.red() + 50) ++green;
      }
    QVERIFY(green > 50);
    if (!path.isEmpty()) QVERIFY(listed.save(path + ".maps.png"));
    clickDcb(21 * 72 + 36 - offset, 78);  // Hide CURRENT.
    scrollToEdge(-1);
    clickDcb(396, 78);
    auto cleared = pane->snapshot();
    const int scopeTop = qRound(96 * scale);
    const QRect scopeArea(0, scopeTop, cleared.width(),
                          cleared.height() - scopeTop);
    QVERIFY(panned.copy(scopeArea) != withoutMaps.copy(scopeArea));
    QCOMPARE(cleared.copy(scopeArea), withoutMaps.copy(scopeArea));
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_MOTION;
    event.motion.windowID = id;
    event.motion.x = w - 18;
    event.motion.y = 12;
    QVERIFY(SDL_PushEvent(&event));
    QTest::qWait(50);
    auto hover = pane->snapshot();
    QCOMPARE(hover.pixelColor(hover.width() - 2, 2), QColor(232, 17, 35));
    QTest::mouseClick(window.findChild<QPushButton*>("createProfile"),
                      Qt::LeftButton);
    QVERIFY(!list->isVisible());
    clickDcb(14, 12);
    clickDcb(80, 171);
    QTRY_VERIFY(window.findChildren<Pane*>().isEmpty());
    QVERIFY(list->isVisible());
    QCOMPARE(list->count(), 1);

    auto reopen = [&] {
      QTest::mouseDClick(window.findChild<QLabel*>("profileName"),
                         Qt::LeftButton);
      int count = 0;
      auto** open = SDL_GetWindows(&count);
      id = count == 1 ? SDL_GetWindowID(open[0]) : 0;
      SDL_free(open);
    };
    reopen();
    QVERIFY(id);
#ifdef __APPLE__
    postNativeKey(SDL_GetWindowFromID(id), SDLK_P, true);
#else
    SDL_Event switchKey{};
    switchKey.type = SDL_EVENT_KEY_DOWN;
    switchKey.key.windowID = id;
    switchKey.key.key = SDLK_P;
    switchKey.key.mod = SDL_KMOD_CTRL | SDL_KMOD_SHIFT;
    QVERIFY(SDL_PushEvent(&switchKey));
#endif
    QTRY_VERIFY(window.findChildren<Pane*>().isEmpty());
    QVERIFY(list->isVisible());
    reopen();
    QVERIFY(id);
    QVERIFY(SDL_GetWindowSize(SDL_GetWindowFromID(id), &w, &h));
    event = {};
    event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    event.button.windowID = id;
    event.button.button = SDL_BUTTON_LEFT;
    event.button.x = w - 18;
    event.button.y = 12;
    QVERIFY(SDL_PushEvent(&event));
    event.type = SDL_EVENT_MOUSE_BUTTON_UP;
    QVERIFY(SDL_PushEvent(&event));
    QTimer watchdog;
    watchdog.setSingleShot(true);
    connect(&watchdog, &QTimer::timeout, [] { QCoreApplication::exit(1); });
    watchdog.start(5000);
    QCOMPARE(QApplication::exec(), 0);
  }
  void catalogRolesAndMetadata() {
    const auto metadata = QJsonDocument::fromJson(R"({"version":1,"facilities":[
            {"id":"ZNY","name":"NEW YORK","type":"ARTCC"},
            {"id":"N90","name":"WRONG TYPE","type":"FSS"},
            {"id":"N90","name":"NEW YORK TRACON","type":"TRACON"},
            {"id":"N90","name":"WRONG TOWER NAME","type":"ATCT"},
            {"id":"JFK","name":"JOHN F KENNEDY INTL","type":"ATCT-TRACON"}]})")
                              .object();
    const auto configuration =
        QJsonDocument::fromJson(
            R"({"version":1,"artcc":"ZNY","facility":"N90","name":"Fallback",
            "starsConfiguration":{"tcps":[{"id":"tcp-a","subset":2,"sectorId":"A"},{"id":"tcp-w","subset":2,"sectorId":"W"}]},
            "positions":[
              {"facility":"N90","position":{"id":"app","name":"Final Approach","callsign":"JFK_A_APP","starsConfiguration":{"tcpId":"tcp-a","colorSet":"Tdw"}}},
              {"facility":"N90","position":{"id":"dep","name":"Departure","frequency":124525000,"callsign":"JFK_DEP","starsConfiguration":{"tcpId":"tcp-a"}}},
              {"facility":"JFK","position":{"id":"tower","name":"Local","frequency":127950000,"callsign":"JFK_TWR","starsConfiguration":{"tcpId":"tcp-w","colorSet":"Tcw"}}},
              {"facility":"JFK","position":{"id":"ground","name":"Ground","callsign":"JFK_GND","starsConfiguration":{"tcpId":"tcp-w"}}},
              {"facility":"JFK","position":{"id":"delivery","name":"Delivery","callsign":"JFK_DEL","starsConfiguration":{"tcpId":"tcp-w"}}},
              {"facility":"N90","position":{"id":"guard","name":"Guard","callsign":"JFK_G_APP","starsConfiguration":{}}}]})")
            .object();
    const ProfileCatalog catalog(metadata, {configuration});
    QCOMPARE(catalog.controllerPositions().size(), 3);
    QCOMPARE(labelFor(catalog.artccs(System::Tcw), "ZNY"), "ZNY (New York)");
    QCOMPARE(labelFor(catalog.facilities(System::Tcw, "ZNY"), "N90"),
             "N90 (New York TRACON)");
    QCOMPARE(catalog.positions(System::Tcw, "ZNY", "N90").size(), 2);
    QCOMPARE(labelFor(catalog.positions(System::Tcw, "ZNY", "N90"), "N90/app"),
             "2A (Final Approach)");
    QCOMPARE(labelFor(catalog.positions(System::Tcw, "ZNY", "N90"), "N90/dep"),
             "2A (Departure, 124.525)");
    QCOMPARE(
        labelFor(catalog.positions(System::Tdw, "ZNY", "JFK"), "N90/tower"),
        "2W (Local, 127.95)");
    QCOMPARE(catalog.facilities(System::Tdw, "ZNY").size(), 1);
    QCOMPARE(labelFor(catalog.facilities(System::Tdw, "ZNY"), "JFK"),
             "JFK (John F Kennedy Intl)");
    QCOMPARE(catalog.positions(System::Tdw, "ZNY", "JFK").size(), 1);
    const auto& tower = catalog.controllerPositions().last();
    QCOMPARE(tower.facility, "JFK");
    QCOMPARE(tower.adaptation, "N90");
    QVERIFY(catalog.positions(System::Tcw, "ZNY", "JFK").isEmpty());
  }

  void bundledCatalog() {
    const auto catalog = ProfileCatalog::load();
    QVERIFY(hasId(catalog.artccs(System::Tcw), "ZNY"));
    QCOMPARE(labelFor(catalog.facilities(System::Tcw, "ZNY"), "N90"),
             "N90 (New York TRACON)");
    const auto options = catalog.positions(System::Tcw, "ZNY", "N90");
    QVERIFY(std::any_of(options.begin(), options.end(), [](const auto& option) {
      return option.label == "2A (Kennedy Final Vector, 132.40)";
    }));
    QCOMPARE(labelFor(catalog.positions(System::Tcw, "ZOA", "NCT"),
                      "NCT/01GEARYX3C80MW4VQFB5TG1YMK"),
             "2W (Area B Woodside, 135.65)");
    QVERIFY(hasId(catalog.facilities(System::Tdw, "ZNY"), "JFK"));
    for (const auto& position : catalog.controllerPositions()) {
      QVERIFY(!position.tcp.isEmpty());
      if (position.system == System::Tcw) {
        QVERIFY(position.callsign.endsWith("_APP") ||
                position.callsign.endsWith("_DEP"));
      } else
        QVERIFY(position.callsign.endsWith("_TWR"));
    }
  }

  void singleOptionPopupFitsRow() {
    for (const bool searchable : {false, true}) {
      SearchSelect selector("Facility");
      selector.setSearchEnabled(searchable);
      selector.resize(400, 38);
      selector.setOptions({{"SJU", "SJU (San Juan Approach)", {}, false}});
      selector.show();
      QTest::mouseClick(&selector, Qt::LeftButton);
      auto* list = selector.findChild<QListWidget*>();
      QTRY_VERIFY(list->isVisible());
      QCOMPARE(list->viewport()->height(),
               list->visualItemRect(list->item(0)).height());
      QCOMPARE(list->verticalScrollBar()->maximum(), 0);
      QTest::keyClick(list, Qt::Key_Escape);
    }
  }

  void searchablePopup() {
    SearchSelect selector("Select facility");
    selector.resize(400, 38);
    QList<SelectionOption> options{
        {"N90", "N90 (New York TRACON)", "JFK_A_APP", false},
        {"A90", "A90 (Boston TRACON)", {}, false}};
    for (int i = 0; i < 20; ++i)
      options.append(
          {QString::number(i), QString("Other facility %1").arg(i), {}, false});
    selector.setOptions(options);
    selector.select("A90");
    selector.show();
    QTest::mouseClick(&selector, Qt::LeftButton);
    auto* search = selector.findChild<QLineEdit*>("selectionSearch");
    auto* list = selector.findChild<QListWidget*>("selectionList");
    auto* popup = selector.findChild<QFrame*>("selectionPopup");
    QTRY_VERIFY(popup->isVisible());
    QTRY_VERIFY(list->verticalScrollBar()->maximum() > 0);
    auto* overlay = list->findChild<QScrollBar*>("overlayScrollBar");
    QVERIFY(overlay && overlay->isVisible());
    overlay->setValue(0);
    QTest::mousePress(overlay, Qt::LeftButton, Qt::NoModifier, QPoint(6, 8));
    QTest::mouseMove(overlay, QPoint(6, 80));
    QTest::mouseRelease(overlay, Qt::LeftButton, Qt::NoModifier, QPoint(6, 80));
    QVERIFY(list->verticalScrollBar()->value() > 0);
    QCOMPARE(list->viewport()->width(), list->width());
    QVERIFY(search->placeholderText().isEmpty());
    const auto icons = search->findChildren<QToolButton*>();
    QCOMPARE(icons.size(), 1);
    auto* icon = icons.first();
    const auto magnifier = icon->icon().cacheKey();
    QTest::keyClick(search, Qt::Key_Space);
    QVERIFY(icon->icon().cacheKey() != magnifier);
    QTest::keyClick(search, Qt::Key_Backspace);
    QCOMPARE(icon->icon().cacheKey(), magnifier);
    QTest::keyClicks(search, "york n90");
    QCOMPARE(list->currentItem()->text(), "N90 (New York TRACON)");
    QVERIFY(list->item(1)->isHidden());
    QTest::keyClick(search, Qt::Key_Escape);
    QCOMPARE(selector.selectedId(), "A90");
    QVERIFY(!popup->isVisible());
    QTest::mouseClick(&selector, Qt::LeftButton);
    QVERIFY(search->text().isEmpty());
    QTest::keyClicks(search, "no-such-facility");
    QVERIFY(!list->currentItem());
    QTest::keyClick(search, Qt::Key_Return);
    QCOMPARE(selector.selectedId(), "A90");
    QTest::mouseClick(icon, Qt::LeftButton);
    QVERIFY(search->text().isEmpty());
    QCOMPARE(icon->icon().cacheKey(), magnifier);
    QVERIFY(!list->item(1)->isHidden());
    QTest::keyClicks(search, "jfk_a");
    QTest::keyClick(search, Qt::Key_Return);
    QCOMPARE(selector.selectedId(), "N90");
    QVERIFY(!popup->isVisible());
    QTest::keyClick(&selector, Qt::Key_Down);
    search->clear();
    QTest::keyClick(search, Qt::Key_Down);
    QTest::keyClick(search, Qt::Key_Return);
    QCOMPARE(selector.selectedId(), "A90");
  }

  void scrollbarTrackingAndIdle() {
    SearchSelect selector("Positions");
    selector.setSearchEnabled(false);
    selector.resize(400, 38);
    QList<SelectionOption> options;
    for (int i = 0; i < 30; ++i)
      options.append(
          {QString::number(i), QString("Position %1").arg(i), {}, false});
    selector.setOptions(options);
    selector.show();
    QTest::mouseClick(&selector, Qt::LeftButton);
    auto* list = selector.findChild<QListWidget*>();
    auto* overlay = list->findChild<QScrollBar*>("overlayScrollBar");
    QTRY_VERIFY(overlay->isVisible());
    QVERIFY(list->selectedItems().isEmpty());
    const auto anchor = overlay->mapTo(list, QPoint());
    list->verticalScrollBar()->setValue(list->verticalScrollBar()->maximum());
    QCoreApplication::processEvents();
    QCOMPARE(overlay->value(), overlay->maximum());
    QCOMPARE(overlay->mapTo(list, QPoint()), anchor);
    QVERIFY(overlay->isVisible());
    QTest::qWait(1500);
    QVERIFY(overlay->isVisible());
    QTest::qWait(850);
    QVERIFY(!overlay->isVisible());
    QTest::mouseMove(list->viewport(), QPoint(40, 80));
    QTRY_VERIFY(overlay->isVisible());
    QCOMPARE(overlay->mapTo(list, QPoint()), anchor);
    list->verticalScrollBar()->setValue(0);
    QCOMPARE(overlay->value(), 0);
    QVERIFY(overlay->isVisible());
  }

  void mainScrollbars() {
    QTemporaryDir directory;
    const auto path = directory.filePath("profiles.json");
    ProfileStore store(path);
    for (int i = 0; i < 12; ++i)
      store.create(
          {{}, QString("Profile %1").arg(i), "TCW", "ZNY", "N90", "N90/test"});
    ProfileWindow window(nullptr, path);
    window.resize(360, 340);
    window.show();
    QVERIFY(window.findChildren<QLabel*>("heading").isEmpty());
    auto* profiles = window.findChild<QListWidget*>("profiles");
    auto* listBar = profiles->findChild<QScrollBar*>("overlayScrollBar");
    QTRY_VERIFY(listBar->isVisible());
    QCOMPARE(listBar->width(), 12);
    profiles->verticalScrollBar()->setValue(
        profiles->verticalScrollBar()->maximum());
    QCOMPARE(listBar->value(), listBar->maximum());
    QTest::mouseClick(window.findChild<QPushButton*>("createProfile"),
                      Qt::LeftButton);
    auto* form = window.findChild<QScrollArea*>("profileFormScroll");
    auto* formBar = form->findChild<QScrollBar*>("overlayScrollBar");
    QTRY_VERIFY(formBar->isVisible());
    QCOMPARE(formBar->width(), 12);
    form->verticalScrollBar()->setValue(form->verticalScrollBar()->maximum());
    QCOMPARE(formBar->value(), formBar->maximum());
    QTest::qWait(2400);
    QVERIFY(!formBar->isVisible());
    form->verticalScrollBar()->setValue(0);
    QTRY_VERIFY(formBar->isVisible());
  }

  void pageNavigationAndDependencies() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    ProfileWindow window(nullptr, directory.filePath("profiles.json"));
    window.show();
    QCOMPARE(window.windowTitle(), "STARS");
    auto* pages = window.findChild<QStackedWidget*>("profilePages");
    QCOMPARE(pages->currentIndex(), 0);
    QTest::mouseClick(window.findChild<QPushButton*>("createProfile"),
                      Qt::LeftButton);
    QCOMPARE(pages->currentIndex(), 1);
    auto* system = window.findChild<SearchSelect*>("systemSelect");
    auto* artcc = window.findChild<SearchSelect*>("artccSelect");
    auto* facility = window.findChild<SearchSelect*>("facilitySelect");
    auto* position = window.findChild<SearchSelect*>("positionSelect");
    auto* name = window.findChild<QLineEdit*>("profileNameInput");
    QVERIFY(name->isEnabled());
    name->setText("JFK Final");
    QCOMPARE(QFontInfo(system->font()).family(), "Inter 18pt");
    QVERIFY(QFontMetrics(materialSymbolsFont()).inFont(QChar(0xE5CF)));
    QCOMPARE(system->selectedId(), "TCW");
    QVERIFY(!facility->isEnabled());
    QVERIFY(!position->isEnabled());
    artcc->select("ZNY");
    QVERIFY(facility->isEnabled());
    facility->select("N90");
    QVERIFY(position->isEnabled());
    for (const auto& option : position->options()) {
      if (option.label.startsWith("2A (")) position->select(option.id);
    }
    QVERIFY(!position->selectedId().isEmpty());
    const auto screenshotPath = qEnvironmentVariable("STARS_UI_SCREENSHOT");
    if (!screenshotPath.isEmpty()) {
      QTest::qWait(200);
      QVERIFY(window.grab().save(screenshotPath + ".png"));
      QTest::mouseClick(position, Qt::LeftButton);
      QTest::qWait(100);
      QVERIFY(position->findChild<QFrame*>("selectionPopup")
                  ->grab()
                  .save(screenshotPath + "-popup.png"));
      QVERIFY(position->findChild<QLineEdit*>()->isVisible());
      QTest::keyClick(position->findChild<QListWidget*>(), Qt::Key_Escape);
    }
    system->select("TDW");
    QCOMPARE(artcc->selectedId(), "ZNY");
    QVERIFY(facility->selectedId().isEmpty());
    QVERIFY(position->selectedId().isEmpty());
    QVERIFY(!position->isEnabled());
    QVERIFY(!hasId(facility->options(), "N90"));
    facility->select("JFK");
    QVERIFY(position->isEnabled());
    QVERIFY(!position->options().isEmpty());
    artcc->select("ZBW");
    QVERIFY(facility->selectedId().isEmpty());
    QVERIFY(!position->isEnabled());
    QTest::mouseClick(window.findChild<QPushButton*>("backToProfiles"),
                      Qt::LeftButton);
    QCOMPARE(pages->currentIndex(), 0);
  }

  void createAndReloadProfile() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("profiles.json");
    ProfileWindow window(nullptr, path);
    window.show();
    auto* profiles = window.findChild<QListWidget*>("profiles");
    QCOMPARE(profiles->count(), 0);
    auto* open = window.findChild<QPushButton*>("createProfile");
    QTest::mouseClick(open, Qt::LeftButton);
    auto* name = window.findChild<QLineEdit*>("profileNameInput");
    auto* save = window.findChild<QPushButton*>("saveProfile");
    auto* system = window.findChild<SearchSelect*>("systemSelect");
    auto* artcc = window.findChild<SearchSelect*>("artccSelect");
    auto* facility = window.findChild<SearchSelect*>("facilitySelect");
    auto* position = window.findChild<SearchSelect*>("positionSelect");
    QVERIFY(name->isEnabled());
    QVERIFY(!save->isEnabled());
    QTest::keyClicks(name, "  JFK Final  ");
    QVERIFY(!save->isEnabled());
    // Enabled inputs remain black; unavailable selectors are lighter gray.
    const auto background = [](QWidget* widget) {
      const auto pixmap = widget->grab();
      const auto ratio = pixmap.devicePixelRatio();
      return pixmap.toImage().pixelColor(int(widget->width() / 2.0 * ratio),
                                         int((widget->height() - 7) * ratio));
    };
    QCOMPARE(background(name), QColor("#000000"));
    QCOMPARE(background(system), QColor("#000000"));
    QCOMPARE(background(facility), QColor("#686870"));
    const auto screenshotPath = qEnvironmentVariable("STARS_UI_SCREENSHOT");
    if (!screenshotPath.isEmpty()) {
      QTest::qWait(100);
      QVERIFY(window.grab().save(screenshotPath + "-initial.png"));
    }
    // Standard dropdowns focus their list directly, with no search field.
    QTest::mouseClick(system, Qt::LeftButton);
    QVERIFY(!system->findChild<QLineEdit*>()->isVisible());
    QTest::keyClick(system->findChild<QListWidget*>(), Qt::Key_Down);
    QTest::keyClick(system->findChild<QListWidget*>(), Qt::Key_Return);
    QCOMPARE(system->selectedId(), "TDW");
    system->select("TCW");
    QTest::mouseClick(artcc, Qt::LeftButton);
    QVERIFY(!artcc->findChild<QLineEdit*>()->isVisible());
    QTest::keyClick(artcc->findChild<QListWidget*>(), Qt::Key_Escape);
    artcc->select("ZNY");
    QCOMPARE(background(facility), QColor("#000000"));
    QTest::mouseClick(facility, Qt::LeftButton);
    QVERIFY(!facility->findChild<QLineEdit*>()->isVisible());
    QTest::keyClick(facility->findChild<QListWidget*>(), Qt::Key_Escape);
    facility->select("N90");
    QCOMPARE(facility->selectedId(), "N90");
    QVERIFY(!save->isEnabled());
    const auto selected = position->options().first().id;
    QTest::mouseClick(position, Qt::LeftButton);
    QVERIFY(position->findChild<QLineEdit*>()->isVisible());
    QTest::keyClicks(position->findChild<QLineEdit*>(), "kennedy final");
    QVERIFY(position->findChild<QListWidget*>()->currentItem()->text().contains(
        "Kennedy Final"));
    QTest::keyClick(position->findChild<QLineEdit*>(), Qt::Key_Escape);
    position->select(selected);
    QVERIFY(save->isEnabled());
    name->setText("   ");
    QVERIFY(!save->isEnabled());
    name->setText("  JFK Final  ");
    QVERIFY(save->isEnabled());
    QTest::mouseClick(save, Qt::LeftButton);
    QCOMPARE(window.findChild<QStackedWidget*>()->currentIndex(), 0);
    QCOMPARE(profiles->count(), 1);
    QCOMPARE(profiles->itemWidget(profiles->item(0))
                 ->findChild<QLabel*>("profileName")
                 ->text(),
             "JFK Final");
    if (!screenshotPath.isEmpty()) {
      QTest::qWait(100);
      QVERIFY(window.grab().save(screenshotPath + "-profiles.png"));
      QTest::mouseMove(window.findChild<QPushButton*>("deleteProfile"));
      QTest::qWait(100);
      QVERIFY(window.grab().save(screenshotPath + "-delete-hover.png"));
    }
    const auto records = ProfileStore(path).load();
    QCOMPARE(records.size(), 1);
    QCOMPARE(records.first().name, "JFK Final");
    QCOMPARE(records.first().system, "TCW");
    QCOMPARE(records.first().facility, "N90");
    QCOMPARE(records.first().position, selected);
    QCOMPARE(records.first().createdDate, QDate::currentDate());
    QCOMPARE(records.first().tcp,
             position->options().first().label.section(" (", 0, 0));
    const auto detail = profiles->itemWidget(profiles->item(0))
                            ->findChild<QLabel*>("profileDetail")
                            ->text();
    QCOMPARE(detail, records.first().tcp + " @ ZNY/N90; " +
                         records.first().createdDate.toString(Qt::ISODate));
    ProfileWindow reopened(nullptr, path);
    QCOMPARE(reopened.findChild<QListWidget*>("profiles")->count(), 1);
    QTest::mouseClick(open, Qt::LeftButton);
    QVERIFY(name->text().isEmpty());
    QVERIFY(artcc->selectedId().isEmpty());
    QVERIFY(!facility->isEnabled());
    QVERIFY(!save->isEnabled());
  }

  void colorEdits() {
    Adaptation editor;
    bool saved = false;
    editor.configure(paletteColors(stars::colors::tdw), {},
                     [&](auto, auto) { saved = true; });
    editor.configureStipple(WxStipple::Custom, {});
    editor.open();
    QDialog* dialog = nullptr;
    for (auto* w : QApplication::topLevelWidgets())
      if (w->objectName() == "adaptationSettings" && w->isVisible())
        dialog = qobject_cast<QDialog*>(w);
    QVERIFY(dialog);
    auto* save =
        dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save);
    auto* search = dialog->findChild<QLineEdit*>("adaptationSearch");
    auto* palette = dialog->findChild<QLineEdit*>("rgbATPAWarning");
    QVERIFY(palette);
    QCoreApplication::processEvents();
    for (const auto& [name, label] :
         QList<QPair<QString, QString>>{{"rgbATPAWarning", "ATPA Warning"},
                                        {"wxRGB", "Stipple Color"},
                                        {"wxTextRGB", "Text Color"}}) {
      auto* edit = dialog->findChild<QLineEdit*>(name);
      auto* swatch = dialog->findChild<QPushButton*>(name + "Swatch");
      QVERIFY(edit && swatch);
      QCOMPARE(edit->mapTo(dialog, QPoint()).x(),
               palette->mapTo(dialog, QPoint()).x());
      QCOMPARE(edit->width(), palette->width());
      edit->setText("1,24,25");
      edit->setCursorPosition(1);
      QTest::keyClick(edit, Qt::Key_Backspace);
      QCOMPARE(edit->text(), ",24,25");
      const auto image = swatch->grab().toImage();
      QCOMPARE(image.pixelColor(4, 4), QColor(Qt::white));
      QCOMPARE(image.pixelColor(image.width() / 2, image.height() / 2),
               QColor(Qt::red));
      if (edit == palette) search->setText("Custom");
      QVERIFY(save->isEnabled());
      QString message;
      QTimer::singleShot(0, [&] {
        if (auto* box =
                qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
          message = box->text();
          box->accept();
        }
      });
      save->click();
      QCOMPARE(message, "Invalid Color rgb(,24,25) in " + label);
      QVERIFY(!saved && dialog->isVisible() && edit->isVisible());
      edit->setCursorPosition(0);
      QTest::keyClicks(edit, "255");
      QCOMPARE(edit->text(), "255,24,25");
      const auto solid = swatch->grab().toImage();
      for (int y = 0; y < solid.height(); ++y)
        for (int x = 0; x < solid.width(); ++x)
          QCOMPARE(solid.pixelColor(x, y), QColor(255, 24, 25));
    }
    save->click();
    QVERIFY(saved);
    QVERIFY(!dialog->isVisible());
  }

  void customWeather() {
    const stars::Fonts a(false), b(true);
    Adaptation editor;
    editor.setPreviewFont(b.sizes[1]);
    stars::CustomStipple saved;
    editor.configure(paletteColors(stars::colors::tdw), {}, [](auto, auto) {});
    editor.configureCustomStipple(saved,
                                  [&](const auto& next) { saved = next; });
    editor.configureStipple(WxStipple::Standard, {});
    for (bool save : {false, true}) {
      editor.open();
      QDialog* dialog = nullptr;
      for (auto* w : QApplication::topLevelWidgets())
        if (w->objectName() == "adaptationSettings" && w->isVisible())
          dialog = qobject_cast<QDialog*>(w);
      QVERIFY(dialog);
      dialog->findChild<QLineEdit*>("adaptationSearch")->setText("Custom");
      auto* custom = dialog->findChild<QWidget*>("wxEditor");
      auto* choose = dialog->findChild<QPushButton*>("wxStippleCustom");
      QVERIFY(custom && choose);
      dialog->findChild<QPushButton*>("wxStippleStandard")->click();
      QVERIFY(!custom->isVisible());
      choose->click();
      QVERIFY(custom->isVisible());
      auto* rows = custom->findChild<QPlainTextEdit*>("wxRows");
      auto* grid = custom->findChild<QWidget*>("wxGrid");
      QVERIFY(rows && grid);
      QCOMPARE(rows->toPlainText().left(8), "C0000000");
      for (int width : {490, 845, 490}) {
        dialog->resize(width, 900);
        QCoreApplication::processEvents();
        QTRY_COMPARE(grid->width(), grid->height());
        QCOMPARE(rows->height(), grid->height());
        QVERIFY(std::abs(grid->width() - 3 * rows->width()) <= 2);
        const auto corner = grid->rect().bottomRight() - QPoint(2, 2);
        QTest::mouseClick(grid, Qt::LeftButton, {}, corner);
        QVERIFY(rows->toPlainText().endsWith("00000001"));
        QTest::mouseClick(grid, Qt::RightButton, {}, corner);
        QVERIFY(rows->toPlainText().endsWith("00000000"));
      }
      custom->findChild<QPushButton*>("wxClear")->click();
      QTest::mouseClick(grid, Qt::LeftButton, {}, QPoint(2, 2));
      QCOMPARE(rows->toPlainText().left(8), "80000000");
      custom->findChild<QPushButton*>("wxRotate")->click();
      QCOMPARE(rows->toPlainText().left(8), "00000001");
      custom->findChild<QPushButton*>("wxMirror")->click();
      QCOMPARE(rows->toPlainText().left(8), "80000000");
      rows->setPlainText("BAD");
      QVERIFY(custom->findChild<QLabel*>("wxError")->isVisible());
      rows->setPlainText(QString("11223344\n").repeated(32));
      auto* rgb = custom->findChild<QLineEdit*>("wxRGB");
      auto* textRgb = custom->findChild<QLineEdit*>("wxTextRGB");
      QCOMPARE(rgb->text(), "255, 255, 255");
      QCOMPARE(textRgb->text(), "255, 255, 255");
      rgb->setText("240, 128, 16");
      textRgb->setText("255, 170, 250");
      auto* preview = custom->findChild<QWidget*>("wxPreview");
      for (const auto* fonts : {&a, &b})
        for (const auto& font : fonts->sizes) {
          editor.setPreviewFont(font);
          QImage image(preview->size(), QImage::Format_RGB32);
          preview->render(&image);
          int expected = 0, actual = 0;
          for (int i = 1; i <= 6; ++i) {
            const auto* glyph = font.glyph('0' + i);
            for (unsigned y = 0; y < glyph->height; ++y)
              for (unsigned x = 0; x < glyph->width; ++x)
                expected += font.pixels[(glyph->y + y) * font.atlasWidth +
                                        glyph->x + x] != 0;
          }
          for (int y = 0; y < image.height(); ++y)
            for (int x = 0; x < image.width(); ++x)
              actual += image.pixel(x, y) == qRgb(255, 170, 250);
          QCOMPARE(actual, expected);
        }
      custom->findChild<QComboBox*>("wxLevel1")->setCurrentIndex(1);
      QCoreApplication::processEvents();
      auto screenshot = qEnvironmentVariable("STARS_CUSTOM_SCREENSHOT");
      if (!screenshot.isEmpty()) QVERIFY(dialog->grab().save(screenshot));
      QVERIFY(custom->minimumSizeHint().width() <=
              dialog->findChild<QScrollArea*>()->viewport()->width() - 12);
      dialog->findChild<QDialogButtonBox*>()
          ->button(save ? QDialogButtonBox::Save : QDialogButtonBox::Cancel)
          ->click();
      QVERIFY(!dialog->isVisible());
      if (!save) QVERIFY(saved == stars::CustomStipple{});
    }
    QCOMPARE(saved.masks[0][0], 0x11223344u);
    QCOMPARE(saved.colors[0], 0xf08010u);
    QCOMPARE(saved.textColor, 0xffaafau);
    QCOMPARE(saved.levels[0], 1u);
  }
  void colorPaletteEditor() {
    const auto defaults = paletteColors(stars::colors::tdw);
    ColorOverrides edited;
    for (qsizetype i = 0; i < defaults.size(); ++i)
      edited.insert(defaults[i].key, QColor::fromRgb(30, 60, i));
    QCOMPARE(edited.size(), defaults.size());
    // Each editable slot maps back to its own member, including every array
    // entry.
    const auto roundTrip =
        paletteColors(adaptedPalette(stars::colors::tdw, edited));
    for (const auto& role : roundTrip)
      QCOMPARE(role.color, edited.value(role.key));

    Adaptation editor;
    ColorOverrides saved;
    editor.configure(defaults, {},
                     [&](const ColorOverrides&, const ColorOverrides& updated) {
                       saved = updated;
                     });
    QJsonObject directions;
    editor.configureAtpa({"AAA36", "BBB24"}, {},
                         [&](const QJsonObject& rules) { directions = rules; });
    QJsonObject listSettings;
    QJsonObject coordination;
    editor.configureCoordinationSettings(
        {{"P1D", QJsonObject{{"title", "DTW DEP"}, {"autoAcknowledge", true}}},
         {"P2D",
          QJsonObject{{"title", "YIP DEP"}, {"autoAcknowledge", false}}}},
        {}, [&](const QJsonObject& s) { coordination = s; });
    editor.configureVfrList(
        {}, [&](const QJsonObject& settings) { listSettings = settings; });
    QJsonObject mappings{{"1201", "#"}};
    editor.configureBeaconSymbols(
        mappings, [&](const QJsonObject& updated) { mappings = updated; });
    bool vfr = false;
    editor.configureVfrSymbol(false, [&](bool enabled) { vfr = enabled; });
    auto stipple = WxStipple::Standard;
    QStringList subset;
    editor.configureSymbols(
        {"2A", "2B", "2C", "2D", "2E"}, {},
        [&](const QStringList& selected) { subset = selected; });
    int duration = 10;
    QString defaultCode = "0477";
    editor.configureAlertRules(duration, defaultCode,
                               [&](int seconds, const QString& code) {
                                 duration = seconds;
                                 defaultCode = code;
                               });
    int lookahead = 15;
    editor.configureCaLookahead(lookahead,
                                [&](int seconds) { lookahead = seconds; });
    editor.configureStipple(stipple,
                            [&](WxStipple selected) { stipple = selected; });
    editor.open();
    QDialog* dialog = nullptr;
    for (auto* widget : QApplication::topLevelWidgets())
      if (widget->objectName() == "adaptationSettings" && widget->isVisible())
        dialog = qobject_cast<QDialog*>(widget);
    QVERIFY(dialog);
    QVERIFY(dialog->findChild<QPushButton*>("wxStippleStandard")->isChecked());
    dialog->findChild<QPushButton*>("wxStippleFAA-HF-STD-010A")->click();
    QCOMPARE(stipple, WxStipple::Faa);
    auto* experimental =
        dialog->findChild<QPushButton*>("wxStippleHF-STD-010 (Experimental)");
    QVERIFY(experimental);
    experimental->click();
    QCOMPARE(stipple, WxStipple::Experimental);
    const auto screenshot = qEnvironmentVariable("STARS_PANE_SCREENSHOT");
    if (!screenshot.isEmpty()) QVERIFY(dialog->grab().save(screenshot));
    QCOMPARE(dialog->findChildren<QScrollArea*>().size(), 1);
    QCOMPARE(dialog->findChild<QLineEdit*>("rgbMapADefault")->text(),
             "255, 255, 0");
    auto* field = dialog->findChild<QLineEdit*>("rgbDCBButton");
    QVERIFY(field);
    field->setText("12, 34, 56");
    auto* search = dialog->findChild<QLineEdit*>("adaptationSearch");
    QVERIFY(search);
    const auto labels = dialog->findChildren<QLabel*>();
    const auto visibleLabel = [&](const QString& text) {
      return std::any_of(labels.cbegin(), labels.cend(),
                         [&](const QLabel* label) {
                           return label->text() == text && label->isVisible();
                         });
    };
    auto* a = dialog->findChild<QCheckBox*>("subset2A");
    auto* d = dialog->findChild<QCheckBox*>("subset2D");
    auto* e = dialog->findChild<QCheckBox*>("subset2E");
    QCOMPARE(a->layoutDirection(), Qt::RightToLeft);
    QTRY_COMPARE(a->y(), d->y());
    QVERIFY(d->x() > a->x() && e->y() > a->y());
    auto* scroll = dialog->findChild<QScrollArea*>();
    QVERIFY(scroll->verticalScrollBar()->maximum() > 0);
    search->setText("ATPA");
    QTRY_COMPARE(scroll->verticalScrollBar()->maximum(), 0);
    int colorsBottom = 0;
    for (auto* label : labels) {
      if (label->isVisible() && label->text().contains("ATPA") &&
          label->text() != "ATPA Qualification")
        colorsBottom = std::max(
            colorsBottom, label->mapTo(dialog, QPoint()).y() + label->height());
    }
    QVERIFY(colorsBottom > 0);
    for (auto* label : labels)
      if (label->text() == "ATPA Qualification") {
        const int gap = label->mapTo(dialog, QPoint()).y() - colorsBottom;
        QVERIFY(gap >= 0 && gap < 32);
      }
    search->setText("Entry Time");
    auto* sortBy = dialog->findChild<QComboBox*>("vfrList_sort");
    QVERIFY(sortBy && sortBy->isVisible());
    QCOMPARE(sortBy->currentText(), "ACID");
    sortBy->setCurrentText("Entry Time");
    search->setText("VFR");
    auto* vfrBox = dialog->findChild<QCheckBox*>("vfrSymbol");
    QVERIFY(vfrBox->isVisible() && !vfrBox->isChecked() && !a->isVisible());
    vfrBox->setChecked(true);
    search->setText("AAA36");
    QVERIFY(visibleLabel("ATPA Qualification") && visibleLabel("AAA36"));
    QVERIFY(!visibleLabel("BBB24"));
    auto* direction = dialog->findChild<QLineEdit*>("ldrDirAAA36");
    QVERIFY(direction);
    QTest::keyClicks(direction, "N,NE,E+6&");
    QCOMPARE(direction->text(), "N,NE,E");
    search->setText("2A");
    QVERIFY(visibleLabel("Position Symbols"));
    auto* first = dialog->findChild<QCheckBox*>("subset2A");
    QVERIFY(first->isVisible() &&
            dialog->findChild<QCheckBox*>("subset2B")->isHidden());
    first->setChecked(true);
    search->setText("  dCb BuTtOn  ");
    QVERIFY(field->isVisible());
    QVERIFY(visibleLabel("Color Palette"));
    QVERIFY(!dialog->findChild<QLineEdit*>("rgbMapADefault")->isVisible());
    QVERIFY(!visibleLabel("WX Stipple"));
    QVERIFY(!visibleLabel("Font Set"));
    search->setText("FAA-HF");
    QVERIFY(visibleLabel("WX Stipple"));
    QVERIFY(!visibleLabel("Color Palette"));
    QVERIFY(!field->isVisible());
    search->setText("Experimental");
    QVERIFY(experimental->isVisible() && experimental->isChecked());
    QTRY_VERIFY(experimental->parentWidget()->minimumSizeHint().width() <=
                dialog->findChild<QScrollArea*>()->viewport()->width() - 12);
    search->setText("Font Set");
    QVERIFY(visibleLabel("Font Set"));
    QVERIFY(dialog->findChild<QPushButton*>("fontSetB")->isVisible());
    search->setText("no such field");
    QVERIFY(visibleLabel("No Matching Settings"));
    const auto icons = search->findChildren<QToolButton*>();
    QCOMPARE(icons.size(), 1);
    QTest::mouseClick(icons.first(), Qt::LeftButton);
    QVERIFY(!visibleLabel("No Matching Settings"));
    QVERIFY(visibleLabel("Color Palette") && visibleLabel("WX Stipple") &&
            visibleLabel("Font Set"));
    QVERIFY(field->isVisible());
    QCOMPARE(field->text(), "12, 34, 56");
    auto* buttons = dialog->findChild<QDialogButtonBox*>();
    buttons->button(QDialogButtonBox::Cancel)->click();
    QVERIFY(saved.isEmpty());
    QVERIFY(subset.isEmpty());
    QVERIFY(!vfr);
    QVERIFY(listSettings.isEmpty());
    editor.open();
    for (auto* widget : QApplication::topLevelWidgets())
      if (widget->objectName() == "adaptationSettings" && widget->isVisible())
        dialog = qobject_cast<QDialog*>(widget);
    field = dialog->findChild<QLineEdit*>("rgbDCBButton");
    QVERIFY(!dialog->findChild<QCheckBox*>("subset2A")->isChecked());
    dialog->findChild<QCheckBox*>("vfrSymbol")->setChecked(true);
    auto* beacon = dialog->findChild<QLineEdit*>("beaconCode");
    QCOMPARE(beacon->text(), "1201");
    beacon->parentWidget()->findChild<QPushButton*>()->click();
    auto* addCode = dialog->findChild<QPushButton*>("addBeaconCode");
    QVERIFY(addCode);
    addCode->click();
    for (auto* edit : dialog->findChildren<QLineEdit*>("beaconCode")) {
      if (edit == beacon) continue;
      edit->setText("0043");
      edit->parentWidget()->findChild<QLineEdit*>("beaconSymbol")->setText("x");
    }
    auto* seconds = dialog->findChild<QSpinBox*>("caLookaheadSeconds");
    QCOMPARE(seconds->value(), 15);
    auto* automatic = dialog->findChild<QCheckBox*>("coordinationAuto_P1D");
    QVERIFY(automatic && automatic->isChecked());
    QVERIFY(
        !dialog->findChild<QCheckBox*>("coordinationAuto_P2D")->isChecked());
    automatic->setChecked(false);
    seconds->setValue(35);
    dialog->findChild<QSpinBox*>("alertDurationSeconds")->setValue(5);
    dialog->findChild<QLineEdit*>("mciDefaultCode")->setText("1200");
    dialog->findChild<QComboBox*>("vfrList_sort")->setCurrentText("Entry Time");
    auto* reopenedDirection = dialog->findChild<QLineEdit*>("ldrDirAAA36");
    QVERIFY(reopenedDirection->text().isEmpty());
    QTest::keyClicks(reopenedDirection, "NW");
    dialog->findChild<QCheckBox*>("subset2B")->setChecked(true);
    QCOMPARE(field->text(), "0, 44, 0");
    field->setText("12, 34, 56");
    dialog->findChild<QDialogButtonBox*>()
        ->button(QDialogButtonBox::Save)
        ->click();
    QCOMPARE(mappings, (QJsonObject{{"0043", "X"}}));
    QCOMPARE(coordination.value("autoAcknowledge").toObject(),
             (QJsonObject{{"P1D", false}}));
    QCOMPARE(lookahead, 35);
    QCOMPARE(duration, 5);
    QCOMPARE(defaultCode, "1200");
    QCOMPARE(listSettings.value("sort").toString(), "Entry Time");
    QVERIFY(vfr);
    QCOMPARE(subset, QStringList{"2B"});
    QCOMPARE(directions.value("AAA36").toString(), "NW");
    QCOMPARE(saved, (ColorOverrides{{"DCBButton", QColor(12, 34, 56)}}));
  }

  void profileAdaptation() {
    QTemporaryDir directory;
    const auto path = directory.filePath("profiles.json");
    QFile legacy(path);
    QVERIFY(legacy.open(QIODevice::WriteOnly));
    legacy.write(
        "{\"version\":1,\"profiles\":[{\"id\":\"legacy\",\"name\":\"Original\","
        "\"system\":\"TCW\","
        "\"artcc\":\"ZNY\",\"facility\":\"N90\",\"position\":\"N90/"
        "position-id\",\"faa_wx_stipple\":true,\"bkc_ceiling\":\"#28323c\"}]}");
    legacy.close();
    ProfileStore store(path);
    QCOMPARE(store.load().first().colors.value("BackgroundCeiling"),
             QColor(40, 50, 60));
    store.create({{}, "Second", "TCW", "ZNY", "N90", "N90/position-id"});
    QVERIFY(store.load().first().fontSetB);
    QCOMPARE(store.load().first().stipple, WxStipple::Faa);
    QCOMPARE(store.load().last().stipple, WxStipple::Standard);
    const QJsonObject sets{
        {"1", QJsonObject{{"name", "WEST"},
                          {"display", QJsonObject{{"range", 65}}}}}};
    QCOMPARE(store.load().first().caLookahead, 15);
    QCOMPARE(store.load().first().alertDuration, 10);
    QCOMPARE(store.load().first().mciDefaultCode, "0477");
    store.setAlertRules("legacy", 5, "1200");
    const QJsonObject coordination{
        {"autoAcknowledge", QJsonObject{{"P1D", false}}}};
    store.setCoordinationSettings("legacy", coordination);
    store.setCaLookahead("legacy", 40);
    store.setPrefSets("legacy", {}, sets);
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,
                             store.setPrefSets("legacy", {}, {}));
    QVERIFY(store.load().first().subsetSymbols.isEmpty());
    QVERIFY(store.load().first().menuSettings.isEmpty());
    QCOMPARE(store.load().first().alertDuration, 5);
    QCOMPARE(store.load().first().mciDefaultCode, "1200");
    QCOMPARE(store.load().first().coordinationSettings, coordination);
    QVERIFY(store.load().last().coordinationSettings.isEmpty());
    QCOMPARE(store.load().first().caLookahead, 40);
    QCOMPARE(store.load().last().caLookahead, 15);
    store.setMenuSetting("legacy", "adsb", true);
    store.setMenuSetting("legacy", "positionHz", 2);
    QCOMPARE(ProfileStore(path).load().first().menuSettings,
             (QJsonObject{{"adsb", true}, {"positionHz", 2}}));
    const QJsonObject display{{"enabled", true},
                              {"reference", "barco471"},
                              {"preserveWhitePoint", false}};
    store.setMenuSetting("legacy", "display", display);
    QCOMPARE(
        ProfileStore(path).load().first().menuSettings["display"].toObject(),
        display);
    QCOMPARE(ProfileStore(path).load().first().prefSets, sets);
    QVERIFY(store.load().last().menuSettings.isEmpty());
    store.setAtpaDirections("legacy", {{"AAA36", "N,NE,E"}});
    QCOMPARE(store.load().first().atpaDirections.value("AAA36").toString(),
             "N,NE,E");
    QVERIFY(store.load().last().atpaDirections.isEmpty());
    QVERIFY(!store.load().first().vfrSymbol.has_value());
    store.setBeaconSymbols("legacy", {{"0043", "#"}});
    QCOMPARE(store.load().first().beaconSymbols.value("0043").toString(), "#");
    QVERIFY(store.load().last().beaconSymbols.isEmpty());
    store.setVfrSymbol("legacy", false);
    QCOMPARE(store.load().first().vfrSymbol, std::optional<bool>{false});
    QVERIFY(!store.load().last().vfrSymbol.has_value());
    store.setVfrSymbol("legacy", std::nullopt);
    QVERIFY(!store.load().first().vfrSymbol.has_value());
    store.setSubsetSymbols("legacy", {"2A"});
    store.setStipple("legacy", WxStipple::Experimental);
    store.setFontSetB("legacy", false);
    store.setColors("legacy", {{"BackgroundCeiling", QColor(80, 40, 20)},
                               {"WX6", Qt::magenta}});
    store.edit("legacy", "Renamed", "N90/position-id", {});
    const auto saved = ProfileStore(path).load();
    QVERIFY(!saved.first().fontSetB && saved.last().fontSetB);
    QCOMPARE(saved.first().subsetSymbols, QStringList{"2A"});
    QVERIFY(saved.last().subsetSymbols.isEmpty());
    QCOMPARE(saved.first().prefSets, sets);
    QVERIFY(saved.last().prefSets.isEmpty());
    QCOMPARE(saved.first().stipple, WxStipple::Experimental);
    QCOMPARE(saved.last().stipple, WxStipple::Standard);
    QCOMPARE(saved.first().colors.value("BackgroundCeiling"),
             QColor(80, 40, 20));
    QCOMPARE(saved.first().colors.value("WX6"), QColor(Qt::magenta));
    QVERIFY(saved.last().colors.isEmpty());
    stars::CustomStipple custom;
    custom.levels[0] = 6;
    custom.textColor = 0x123456;
    custom.colors[5] = 0xdead00;
    custom.masks[5][31] = 0xffffffff;
    store.setCustomStipple("legacy", custom);
    store.setStipple("legacy", WxStipple::Custom);
    const auto loaded = store.load();
    QVERIFY(loaded.first().customStipple == custom);
    QCOMPARE(loaded.first().stipple, WxStipple::Custom);
    QVERIFY(loaded.last().customStipple == stars::CustomStipple{});
    store.setColors("legacy", {{"WX6", QColor{}}});
    const auto restored = store.load().first();
    QVERIFY(!restored.colors.contains("WX6"));
    QCOMPARE(restored.colors.value("BackgroundCeiling"), QColor(80, 40, 20));
  }

  void renameAndDeleteProfile() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("profiles.json");
    ProfileStore store(path);
    const auto positions =
        ProfileCatalog::load().positions(System::Tcw, "ZNY", "N90");
    QVERIFY(positions.size() >= 2);
    const auto original =
        store.create({{}, "Original", "TCW", "ZNY", "N90", positions.last().id})
            .first();
    ProfileWindow window(nullptr, path);
    window.show();
    QTest::mouseClick(window.findChild<QPushButton*>("renameProfile"),
                      Qt::LeftButton);
    auto* editor = window.findChild<QLineEdit*>("profileNameInput");
    QVERIFY(editor->isVisible());
    const auto screenshotPath = qEnvironmentVariable("STARS_UI_SCREENSHOT");
    if (!screenshotPath.isEmpty()) {
      QTest::qWait(100);
      QVERIFY(window.grab().save(screenshotPath + "-inline-rename.png"));
    }
    QVERIFY(!QApplication::activeModalWidget());
    editor->setText("Cancelled");
    QTest::mouseClick(window.findChild<QPushButton*>("backToProfiles"),
                      Qt::LeftButton);
    QCOMPARE(store.load().first().name, "Original");
    QVERIFY(!editor->isVisible());
    QTest::mouseClick(window.findChild<QPushButton*>("renameProfile"),
                      Qt::LeftButton);
    auto* selector = window.findChild<SearchSelect*>("positionSelect");
    QCOMPARE(selector->selectedId(), original.position);
    QVERIFY(!window.findChild<SearchSelect*>("facilitySelect")->isVisible());
    const auto chosen = selector->options().first().id;
    selector->select(chosen);
    editor->setText("  Renamed  ");
    QTest::keyClick(editor, Qt::Key_Return);
    QCOMPARE(store.load().first().name, "Renamed");
    QCOMPARE(store.load().first().id, original.id);
    QCOMPARE(store.load().first().createdDate, original.createdDate);
    QCOMPARE(store.load().first().position, chosen);
    QCOMPARE(
        window.findChild<QListWidget*>("profiles")
            ->itemWidget(window.findChild<QListWidget*>("profiles")->item(0))
            ->findChild<QLabel*>("profileName")
            ->text(),
        "Renamed");
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,
                             store.edit(original.id, "   ", chosen, {}));
    QCOMPARE(store.load().first().name, "Renamed");
    QTimer::singleShot(0, [] {
      auto* dialog =
          qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
      QVERIFY(dialog);
      QCOMPARE(dialog->icon(), QMessageBox::NoIcon);
      const auto path = qEnvironmentVariable("STARS_UI_SCREENSHOT");
      if (!path.isEmpty())
        QVERIFY(dialog->grab().save(path + "-delete-dialog.png"));
      QCOMPARE(dialog->text(), QStringLiteral("Delete \"Renamed\"?"));
      QTest::keyClick(dialog, Qt::Key_Escape);
    });
    QTest::mouseClick(
        window.findChild<QListWidget*>("profiles")
            ->itemWidget(window.findChild<QListWidget*>("profiles")->item(0))
            ->findChild<QPushButton*>("deleteProfile"),
        Qt::LeftButton);
    QCOMPARE(store.load().size(), 1);
    QTimer::singleShot(0, [] {
      auto* dialog =
          qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
      QVERIFY(dialog);
      dialog->findChild<QPushButton*>("confirmDeleteProfile")->click();
    });
    QTest::mouseClick(
        window.findChild<QListWidget*>("profiles")
            ->itemWidget(window.findChild<QListWidget*>("profiles")->item(0))
            ->findChild<QPushButton*>("deleteProfile"),
        Qt::LeftButton);
    QVERIFY(store.load().isEmpty());
    QCOMPARE(window.findChild<QListWidget*>("profiles")->count(), 0);
  }

  void preserveProfilesOnInvalidInput() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("profiles.json");
    ProfileStore store(path);
    const Profile profile{{}, "Test", "TCW", "ZNY", "N90", "N90/position-id"};
    store.create(profile);
    auto invalid = profile;
    invalid.name = "   ";
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, store.create(invalid));
    QCOMPARE(store.load().size(), 1);
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("invalid json");
    file.close();
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, store.create(profile));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), QByteArray("invalid json"));
  }
};

int main(int argc, char** argv) {
  // Cocoa dead keys and native window events require a native Qt event loop.
  const bool native = qEnvironmentVariableIsSet("STARS_TEST_PANE") ||
                      qEnvironmentVariableIsSet("STARS_TEST_N90_TARGETS") ||
                      qEnvironmentVariableIsSet("STARS_TEST_NCT_WEATHER");
  if (!native && qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
    qputenv("QT_QPA_PLATFORM", "offscreen");
  QApplication app(argc, argv);
  applyTheme(app);
  ProfileUiTest test;
  return QTest::qExec(&test, argc, argv);
}

#include "profiles.moc"
