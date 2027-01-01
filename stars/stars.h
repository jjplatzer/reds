#pragma once
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QMap>
#include <QPointF>
#include <QSet>
#include <QSizeF>
#include <QString>
#include <optional>

#include "../aviation/altimeter.h"
#include "../radar/latlon.h"
#include "../renderer/font.h"
#include "atpa.h"
#include "ca.h"
#include "colors.h"
#include "crda.h"
#include "datablock.h"
#include "dcb.h"
#include "font.h"
#include "fusion.h"
#include "msaw.h"
#include "net/track.h"
#include "nexrad.h"
#include "restrictions.h"

namespace stars {
// Geographic state is independent of window pixels and survives resize/DPI
// changes.
class STARSPane {
 public:
  static constexpr int initialRangeNM = 50;
  enum class List { None, Geographic, Current };
  STARSPane();
  explicit STARSPane(const QString& position, const QString& tcp = {});
  STARSPane(const STARSPane&) = delete;
  STARSPane& operator=(const STARSPane&) = delete;
  STARSPane(STARSPane&&) = delete;
  STARSPane& operator=(STARSPane&&) = delete;
  STARSPane(const QJsonObject& config, const QString& position,
            const QString& tcp = {});
  static STARSPane load(const QString& position);
  static std::shared_ptr<const renderer::CmdBuffer> geometry(
      const QJsonObject& geojson);
  void loadBundle(const QJsonObject& bundle);
  void toggleMap(int id);
  bool visible(int id) const { return visible_.contains(id); }
  void clearMaps() { visible_.clear(); }
  void toggleList(List list) {
    auto& visible = prefs_.lists["TX"].visible;
    visible = !visible || list_ != list;
    list_ = list;
  }
  List list() const {
    return prefs_.lists.value("TX").visible ? list_ : List::None;
  }
  QString listText() const;
  double range() const { return range_; }
  QPointF center() const {
    return offCenter_ ? userCenter_ : defaultCenter_;
  }  // lon, lat
  bool offCenter() const { return offCenter_; }
  void toggleCenter() { offCenter_ = !offCenter_; }
  bool placingCenter() const { return placing_; }
  void placeCenter() {
    placing_ = !placing_;
    if (placing_) offCenter_ = true;
  }
  void finishCenter() { placing_ = false; }
  QPointF geographic(QPointF pixel, QSizeF size) const;
  QPointF screen(QPointF lonlat, QSizeF size) const;
  renderer::Mat4 projection(QSizeF size) const;
  void pan(QPointF delta, QSizeF size);
  void zoom(double wheel, bool control, QPointF mouse, QSizeF size);
  void draw(renderer::CmdBuffer& cb, const Fonts& fonts, int width, int height,
            int pixelWidth, int pixelHeight, int top);
  const QString& artcc() const { return artcc_; }
  QRectF weatherBounds(QSizeF size) const;
  QStringList altimeterStations() const;
  QStringList facilityAltimeterStations() const;
  QStringList systemListText(const QString& id) const;
  void resetTraffic();
  void previewVolume() { volumePreview_.setRemainingTime(250); }
  bool previewingVolume() const { return !volumePreview_.hasExpired(); }
  bool spcAudioWanted(QSizeF size) const;
  bool conflictAudioWanted(Conflict kind) const;
  void setMciDefaultCode(QString code) { mciDefaultCode_ = code; }
  void setAlertDuration(int seconds) { alertDuration_ = seconds; }
  bool msawAudioWanted() const;
  bool alertEnabled(const QString& function) const;
  Datablock trackDatablock(const net::RadarTrack& track) const;
  QStringList selectedRunways(const QString& airport,
                              const QString& direction) const {
    return atpa_.selectedRunways(airport, direction);
  }
  bool atpaEnabled() const { return atpa_.enabled(); }
  QStringList atpaVolumes() const { return atpa_.volumeIds(); }
  void setAtpaDirections(const QJsonObject& rules) {
    atpa_.setDirections(rules);
    atpa_.update(traffic_.tracks(), true);
    updateConflicts();
  }
  void setAtpaDisplay(QChar control, bool on) {
    atpa_.setDisplay(control, on, prefs_);
  }
  const auto& radarTracks() const { return traffic_.tracks(); }
  QString broadcastIdentity(const net::RadarTrack& track) const {
    return fusion_.readoutIdentity(track, trafficMs_);
  }
  bool trafficCurrent() const { return traffic_.processedThrough(trafficMs_); }
  bool trafficInitialized() const { return traffic_.initialized(); }
  bool assisted() const { return fusion_.assisted(); }
  void setAssistance(bool enabled, QObject* owner) {
    fusion_.setAssistance(
        enabled, enabled ? &net::adsb::Service::shared() : nullptr, owner);
  }
  void setTrackQuality(bool enabled) { trackQuality_ = enabled; }
  bool trackQuality() const { return trackQuality_; }
  void setReconstructionMode(ReconstructionMode mode) { fusion_.setMode(mode); }
  ReconstructionMode reconstructionMode() const { return fusion_.mode(); }
  QPointF displayPosition(const net::RadarTrack& target) const;
  void updateTraffic(const net::TaisCache& cache, qint64 ms);
  bool useTaisLeaderDirection() const { return taisLeaderDirection_; }
  void toggleTaisLeaderDirection() {
    taisLeaderDirection_ = !taisLeaderDirection_;
    if (taisLeaderDirection_) dcb_.cancelLeaderAdjustment();
  }
  bool assignedAltitudesHidden() const { return hideAssignedAltitudes_; }
  void toggleAssignedAltitudes() {
    hideAssignedAltitudes_ = !hideAssignedAltitudes_;
  }
  void setBeaconReadout(bool held) { beaconReadout_ = held; }
  void updateTfr(qint64 ms) { restrictions_.tfr.update(ms); }
  void seekTfr() { restrictions_.tfr.seek(); }
  void beginPlayback(qint64 second);
  void setAltimeters(aviation::Altimeters readings, qint64 second);
  struct AirportSetting {
    QString text;
    bool missing;
  };
  QList<AirportSetting> airportSettings() const;
  QString systemSetting() const;
  struct SsaText {
    QString text;
    renderer::RGB color;
    bool blink = false;
  };
  using SsaRow = QList<SsaText>;
  QList<SsaRow> ssaRows() const;
  void setWeather(WeatherPictures pictures) { weather_ = std::move(pictures); }
  void resetWeather();
  QString positionTcp() const { return tcp_; }
  QString positionFacility() const { return positionFacility_; }
  QStringList positionCodes() const {
    auto codes = localTCPs_.values();
    codes.sort();
    return codes;
  }
  const ConflictPlayback& playbackConflicts() const {
    return conflictPlayback_;
  }
  void setCaLookahead(int seconds) {
    conflicts_.lookaheadSeconds = seconds;
    updateConflicts();
  }
  void setVfrList(QJsonObject settings);
  QPointF vfrListPosition() const;
  void setBeaconSymbols(QJsonObject symbols) {
    beaconSymbols_ = std::move(symbols);
  }
  bool defaultVfrSymbol() const { return vfrSymbol_; }
  void setVfrSymbol(std::optional<bool> value) { vfrSymbolOverride_ = value; }
  void setSubsetSymbols(QStringList codes) {
    subsetSymbols_ = std::move(codes);
  }
  void setCustomStipple(const CustomStipple& custom) {
    customStipple_ = custom;
  }
  void setStipple(WxStipple mode) { stipple_ = mode; }
  bool weatherAvailable(int level) const {
    return weather_[0] && weather_[0]->levels.at(level - 1).fill;
  }
  const colors::Palette& palette() const { return palette_; }
  const colors::Palette& defaultPalette() const { return *defaultPalette_; }
  void setPalette(const colors::Palette& palette) { palette_ = palette; }
  renderer::RGB mapColor(int id) const;
  QJsonObject coordinationDefaults() const;
  int departureLookaheadSeconds() const;
  void setCoordinationSettings(const QJsonObject& settings);
  QJsonObject preferenceSnapshot() const;
  void applyPreferenceSnapshot(const QJsonObject& snapshot);
  void configurePrefSets(QJsonObject sets, SavePrefSets save) {
    dcb_.configurePrefSets(std::move(sets), std::move(save));
  }
  Preferences& preferences() { return prefs_; }
  const Preferences& preferences() const { return prefs_; }
  bool adjusting() const { return dcb_.adjusting(); }
  bool key(const QString& key);
  bool keyboardKey(const QString& id);
  int dcbHeight() const { return showDcb_ ? Dcb::height : 0; }
  QString preview() const;
  void setRecordingTime(QString utc) { recordingTime_ = std::move(utc); }
  struct Track {
    QPointF location;
    QString acid, assignedBeacon;
    double groundSpeed{};
    bool associated{};
  };
  void setTracks(QMap<QString, Track> tracks);
  // Input is pane-local, excluding the application's title bar. Window
  // borders and platform event normalization belong to the host.
  void hover(QPointF mouse) {
    cursor_ = mouse;
    dcb_.motion(mouse);
  }
  void motion(QPointF mouse, QPointF movement, QSizeF size, bool rightButton,
              bool canPan);
  void wheel(QPointF mouse, float delta, bool control, QSizeF size);
  void toggleHighlight(QPointF mouse, QSizeF size);
  void press(QPointF mouse, QSizeF size);
  void release(QPointF mouse, QSizeF size = {});
  void cancelPointer() {
    scopePressed_ = false;
    hover({-1, -1});
    dcb_.release();
  }

 private:
  Preferences prefs_;
  QDeadlineTimer volumePreview_{0};
  Dcb dcb_;
  bool showDcb_ = true, scopePressed_ = false;
  QPointF cursor_{-1, -1};
  QString input_, response_;
  bool abcDirection_ = false;
  QList<std::pair<QString, qint64>> readoutPlans_;
  QString readoutIdentifier_;
  QString readoutTrack_, trackText_;
  qint64 readoutFirstMrt_{};
  void updateTrackReadout();
  void selectReadout(const QString& identifier, const QString& track = {});
  static QString suspendedAltitudeText(const net::FlightPlan& plan,
                                       std::optional<int> modeC,
                                       const QString& beacon);
  QString flightPlanReadout() const;
  QStringList pendingAtpaLines_;
  QString nextAtpaPage();
  enum class Mode {
    None,
    Multi,
    Coordination,
    Suspend,
    CA,
    Min,
    Restriction,
    Range,
    Weather,
    Maps
  };
  std::optional<std::array<bool, 6>> previousWeather_;
  Mode mode_ = Mode::None;
  bool repeatTerrain_ = false;
  struct Acknowledgement {
    QString code, address;
    qint64 firstMrt, at;
    bool applies(const net::RadarTrack& track, qint64 ms) const {
      return code == track.report.beacon && address == track.report.address &&
             at <= ms && at >= track.beaconSinceMs && at >= track.firstMrtMs &&
             track.report.mrtMs >= firstMrt;
    }
  };
  struct LowAltitudeEvent {
    QString address, owner;
    qint64 firstMrt{}, association{};
    std::optional<qint64> since;
    bool acknowledged{}, suppressed{}, disabled{};
    bool matches(const net::RadarTrack& track) const {
      return address == track.report.address && firstMrt == track.firstMrtMs &&
             association == track.associationSinceMs && owner == track.owner;
    }
  };
  std::optional<MsawAirspace> msawAirspace_;
  std::optional<qint64> msawSync_;
  struct ApproachObservation {
    QString procedure, airport, address;
    qint64 firstMrt{}, association{}, start{}, last{};
    QPointF startPosition;
    double startAlong{}, lastAlong{};
  };
  QMap<QString, ApproachObservation> msawApproaches_;
  bool establishedOnFinal(const net::RadarTrack& track);
  bool lowAltitudeCondition(const net::RadarTrack& track);
  bool msawEvaluated_ = false;
  void updateMsaw(bool changed);
  const LowAltitudeEvent* msawAlert(const net::RadarTrack& track) const;
  bool msawCommand(const QString& key);
  struct MciSuppression {
    QString owner, acid, plan, code, address;
    qint64 since, generation;
  };
  QString suppressedCode(const net::RadarTrack& track) const;
  void caTrackCommand(const QString& key);
  void mciCommand(QString key, QString code);
  bool localConflict(const ConflictPlayback::Pair& pair) const;
  QString mciDefaultCode_ = "0477";
  int alertDuration_ = defaultAlertDurationSeconds;
  struct IndicatorAck {
    QString plan, address;
    qint64 at;
    bool applies(const net::RadarTrack& track, qint64 ms) const {
      return track.report.plan && track.report.plan->sfpn == plan &&
             track.report.address == address && ms >= at &&
             track.firstMrtMs <= at && track.indicatorSinceMs <= at &&
             track.associationSinceMs <= at;
    }
  };
  struct SuspendedLabel {
    QString text;
    qint64 mrt;
  };
  using SuspendedLabels = QMap<QString, SuspendedLabel>;
  // TI 6191.409 §5.6.3. Zero hides the field without changing the recorded
  // plan.
  struct RequestedAltitudeEdit {
    QString plan, acid, address;
    qint64 at;
    int recorded, feet;
    bool applies(const net::RadarTrack& track, qint64 ms) const {
      const auto& fp = track.report.plan;
      return fp && !fp->deleted && fp->sfpn == plan && fp->acid == acid &&
             fp->requestedAltitude == recorded &&
             track.report.address == address && ms >= at &&
             track.firstMrtMs <= at && track.associationSinceMs <= at;
    }
  };
  struct AlertSite {
    QMap<QString, RequestedAltitudeEdit> requestedAltitudes;
    QMap<QString, std::weak_ptr<SuspendedLabels>> ownerLabels;
    QMap<QString, MciSuppression> mci;
    QMap<ConflictPlayback::Pair, ConflictEvent> conflictAck;
    QMap<QString, LowAltitudeEvent> lowAltitude;
    QSet<QString> inhibited;
    QMap<QString, Acknowledgement> acknowledged;
    QMap<QString, IndicatorAck> indicatorAcks;
    QMap<QString, net::BeaconAssignment> beaconAssignments;
  };
  std::shared_ptr<AlertSite> alertSite_ = std::make_shared<AlertSite>();
  struct SlewSelection {
    qint64 firstMrt{}, associationSince{};
    QString address;
    std::optional<bool> beacon;
    QDeadlineTimer readout{0};
    QString planId, acid;
    std::optional<int> direction;
    std::optional<bool> requestedAltitude;
    bool suspendedAltitude = false;
    bool singlePtl = false, quickLook = false, highlighted = false;
    std::optional<Acknowledgement> acknowledged;
  };
  QMap<QString, SlewSelection> selections_;
  void configureAlertSite();
  bool supervisorCommand();
  QString closestTrack(QPointF pixel, QSizeF size) const;
  Crda crda_;
  struct GhostHit {
    int pair = -1;
    QPointF center;
    QList<QRectF> labels;
  };
  QMap<QString, Crda::Selection> ghostSelections_;
  QMap<QString, GhostHit> ghostHits_;
  void drawCrdaDiagrams(renderer::CmdBuffer& cb, QSizeF size, float dpi);
  void drawCrdaGhosts(renderer::CmdBuffer& cb, const Fonts& fonts, QSizeF size,
                      float dpi);
  bool crdaSlew(QPointF mouse, const QString& key);
  bool crdaCommand();
  Restrictions restrictions_;
  void restrictionCommand(std::optional<QPointF> point = {});
  void drawRestrictions(renderer::CmdBuffer& cb, const Fonts& fonts,
                        QSizeF size, float dpi) const;
  bool toolSlew(const QString& key, QPointF point);
  void editRequestedAltitude(const QString& key);
  std::optional<int> requestedAltitudeEdit(const net::RadarTrack& track) const;
  bool automaticPtl(const net::RadarTrack& track) const;
  void updateDwell(QSizeF size);
  void drawMinSep(renderer::CmdBuffer& cb, const Fonts& fonts, QSizeF size,
                  float dpi) const;
  QString minFirst_, dwellTrack_;
  qint64 minPendingGeneration_{};
  std::array<QString, 2> minPair_;
  std::array<qint64, 2> minGeneration_{};
  QPointF dwellCursor_{-1, -1};
  qint64 dwellGeneration_{};
  void selectTrack(const QString& key);
  bool spcAcknowledged(const net::RadarTrack& track) const;
  void pruneSelections();
  void clearBeaconOverrides();
  struct Endpoint {
    QPointF location;
    QString track;
  };
  std::optional<Endpoint> start_;
  std::vector<std::array<Endpoint, 2>> lines_;
  QMap<QString, Track> tracks_;
  void designate(Endpoint endpoint);
  void slew(QPointF mouse, QSizeF size);
  void drawRangeBearingLines(renderer::CmdBuffer& cb, const Fonts& fonts,
                             int width, int height, float dpi) const;
  void drawPreviewArea(renderer::CmdBuffer& cb, const Fonts& fonts, int width,
                       int height, QRectF ssa) const;
  void drawRangeRings(renderer::CmdBuffer& cb, int width, int height,
                      float dpi) const;
  void drawCompass(renderer::CmdBuffer& cb, const Fonts& fonts, int width,
                   int height, int pixelWidth, int pixelHeight) const;
  QString recordingTime_, primaryAirport_;
  struct AirportStation {
    QString id, label;
  };
  QList<AirportStation> ssaAirports_, facilityStations_;
  struct TowerList {
    QString airport;
    QPointF location;
    double range;
  };
  QList<TowerList> towerLists_;
  struct CoordinationEntry {
    QString gufi, acid, beacon, fix, wake, identity;
    qint64 triggerNs{};
    bool acknowledged{};
  };
  struct CoordinationChannel {
    QString title, airport;
    QSet<QString> receivers;
    bool sender{}, defaultAuto{}, automatic{}, alwaysTitle{}, more{}, numbers{};
    ListPreferences defaults;
    QList<CoordinationEntry> entries;
  };
  // Local list entries only. Never insert future reports into radar traffic.
  QMap<QString, net::ListedPlan> pendingDepartures_;
  struct DepartureTimeline;
  std::shared_ptr<DepartureTimeline> departureTimeline_;
  struct AirportSurface;
  QMap<QString, std::shared_ptr<AirportSurface>> surfaces_;
  QMap<QString, CoordinationChannel> coordination_;
  QMap<QString, QList<double>> runwayHeadings_;
  QDeadlineTimer coordinationTitles_{0};
  int titleSeconds_ = 30;
  bool inferDepartures_ = true;
  void coordinationCommand();
  bool updateCoordination(const net::TaisCache& cache);
  QStringList coordinationText(const QString& id) const;
  QSet<QString> areaAirports_;
  QMap<QString, QStringList> listRows_;
  void updateConflicts();
  ConflictDetector conflicts_;
  ConflictPlayback conflictPlayback_;
  QJsonObject vfrList_;
  struct VfrRow {
    qint64 time;
    QString acid, code, destination, number, planKey;
    bool duplicateAcid, duplicateCode, inhibited;
  };
  QMap<QString, VfrRow> vfrRows_;
  bool vfrListInitialized_ = false;
  struct TabNumbers {
    QMap<QString, int> assigned;
    int next = 0;
    void update(const QStringList& ordered, const QSet<QString>& retained);
  };
  QMap<QString, TabNumbers> tabNumbers_;
  std::shared_ptr<SuspendedLabels> suspendedLabels_ =
      std::make_shared<SuspendedLabels>();
  QObject planTraceOwner_;
  QMap<QString, net::adsb::Consumer> planTraces_;
  quint64 planTraceRevision_{};
  qint64 listSecond_ = -1;
  void updateListRows();
  QString airportKey(const QString& raw) const;
  bool setupList(std::optional<QPointF> position = {});
  void drawSystemLists(renderer::CmdBuffer& cb, const Fonts& fonts,
                       QSizeF size) const;
  aviation::Altimeters altimeters_;
  qint64 altimeterSecond_{};
  struct EnteredAltimeter {
    int hundredths;
    char mode;
    qint64 enteredAt;
  };
  QMap<QString, EnteredAltimeter> enteredAltimeters_;
  struct StationSetting {
    int hundredths;
    char status;
    bool missing;
  };
  std::optional<StationSetting> stationSetting(const QString& id) const;
  QString adaptedAltimeterStation(const QString& code) const;
  struct GeneralInfo {
    QString code, text;
  };
  std::array<GeneralInfo, 10> gi_;
  bool archiveAvailable_ = false;
  struct SpcTone {
    qint64 generation, since;
    bool eligible;
  };
  QMap<QString, SpcTone> spcTones_;
  QSet<QString> activeConditions_;
  QStringList giLines() const;
  QStringList quickLookLines() const;
  QString modifyGeneralInfo(QString argument);
  bool quickLookCommand(QString argument);
  QString modifyAltimeter(const QString& argument);

  QRectF drawSSA(renderer::CmdBuffer& cb, const Fonts& fonts, int width,
                 int height) const;
  void configure(const QJsonObject& config, const QString& position,
                 const QString& tcp);
  void drawVideoMaps(renderer::CmdBuffer& cb, float dpi) const;
  void drawVideoMapsList(renderer::CmdBuffer& cb,
                         const renderer::FontSize& font,
                         renderer::TextureID texture, int width,
                         int height) const;
  struct Map {
    QString id, name, shortName, category;
    std::shared_ptr<const renderer::CmdBuffer> commands;
  };
  QMap<int, Map> maps_;
  std::vector<std::pair<int, Map>> listing_;
  QSet<int> visible_;
  QString positionFacility_, facility_, artcc_, tcp_;
  QStringList subsetSymbols_;
  QSet<QString> localTCPs_;
  QSet<QString> secondaryTriangleAirports_;
  bool secondaryTriangleAllAirports_{};
  bool automaticConsolidation_ = false;
  QMap<QString, QString> consolidationParents_;
  QString consolidationLine_;
  QSet<QString> staffedTCPs_;
  void updateConsolidation();
  QString departureOwner(QString assigned) const;
  bool adsIndicators_ = true;
  bool taisLeaderDirection_ = false, hideAssignedAltitudes_ = false;
  QJsonObject beaconSymbols_;
  std::optional<bool> vfrSymbolOverride_;
  bool vfrSymbol_ = true, beaconReadout_ = false,
       defaultRequestedAltitude_ = false;
  QString altitudeFilters(bool ssa) const;
  Atpa atpa_;
  net::Traffic traffic_;
  friend struct PlaybackTrial;
  Fusion fusion_;
  bool trackQuality_ = true;
  bool filtered(const net::RadarTrack& track) const;
  bool atpaCommand(bool selected = false, const QString& track = {});
  void drawAtpa(renderer::CmdBuffer&, const Fonts&, QSizeF, float) const;
  qint64 trafficMs_{};
  void drawTraffic(renderer::CmdBuffer&, const Fonts&, QSizeF, float) const;
  CustomStipple customStipple_;
  WxStipple stipple_ = WxStipple::Standard;
  WeatherPictures weather_, historyPictures_;
  QElapsedTimer historyTimer_;
  int historyIndex_ = 0;
  void updateWeatherHistory();
  const colors::Palette* defaultPalette_ = &colors::tcw;
  colors::Palette palette_ = colors::tcw;
  void drawWeather(renderer::CmdBuffer& cb, QSizeF size) const;
  QPointF defaultCenter_, userCenter_;
  double range_ = initialRangeNM, longitudeScale_ = 1;
  bool offCenter_ = false, placing_ = false, bundleLoaded_ = false;
  List list_ = List::Geographic;
  radar::LatLonTransformations transformations(QSizeF size) const;
  void ensureBundle();
};
}  // namespace stars
