#include <algorithm>
#include <cmath>

#include "net/tais.h"
#include "stars.h"

namespace stars {
namespace {
constexpr qint64 kSpcToneDurationMs = 10000;
// Circumradii in logical pixels, estimated from DESIREE displays.
constexpr float primaryTargetRadius = 7.5f;
constexpr float historyTargetRadius = 4.0f;
constexpr float leaderHalfExtent = 8.0f;
constexpr float datablockClearance = 3.0f;
constexpr float datablockLift = 1.5f;

renderer::FontSize makeTrackMasks() {
  renderer::FontSize atlas;
  const auto add = [&](char slot, float radius) {
    const int half = static_cast<int>(std::ceil(radius));
    const auto side = static_cast<unsigned>(2 * half);
    atlas.glyphs[slot] = {atlas.atlasWidth, 0, side, side, -half, -half, 0};
    atlas.atlasWidth += side;
    atlas.atlasHeight = std::max(atlas.atlasHeight, side);
  };
  add('P', primaryTargetRadius);
  add('H', historyTargetRadius);
  atlas.glyphCount = 'P' + 1;
  atlas.pixels.resize(atlas.atlasWidth * atlas.atlasHeight);
  const auto rasterize = [&](char slot, float radius) {
    const auto& g = atlas.glyphs[slot];
    // Test texel centers against the axis-aligned and diagonal edges of
    // the regular octagon with its first vertex at pi/8.
    constexpr float a = .92387953f, b = .38268343f;
    for (unsigned y = 0; y < g.height; ++y) {
      for (unsigned x = 0; x < g.width; ++x) {
        const float dx = std::abs(float(x) + .5f + g.offsetX);
        const float dy = std::abs(float(y) + .5f + g.offsetY);
        if (std::max(dx, dy) <= a * radius && dx + dy <= (a + b) * radius)
          atlas.pixels[y * atlas.atlasWidth + g.x + x] = 255;
      }
    }
  };
  rasterize('P', primaryTargetRadius);
  rasterize('H', historyTargetRadius);
  return atlas;
}
}  // namespace

const renderer::FontSize& Fonts::trackMasks() {
  static const auto masks = makeTrackMasks();
  return masks;
}

QPointF STARSPane::displayPosition(const net::RadarTrack& target) const {
  if (target.report.frozen || target.specialCoast)
    return *target.report.location;
  const auto* view = fusion_.display(target.report.number);
  return view ? view->position : *target.report.location;
}

void STARSPane::resetTraffic() {
  if (alertSite_.use_count() <= 2) {
    alertSite_->mci.clear();
    alertSite_->conflictAck.clear();
  }
  conflictPlayback_.clear();
  fusion_.reset();
  msawSync_.reset();
  msawApproaches_.clear();
  msawEvaluated_ = false;
  if (alertSite_.use_count() <= 2) alertSite_->lowAltitude.clear();
  selections_.clear();
  minPair_ = {};
  minFirst_.clear();
  dwellTrack_.clear();
  // The registry retains one site reference. Other open panes may still be
  // displaying an owned SPC that was acknowledged at this workstation.
  if (alertSite_.use_count() <= 2) {
    alertSite_->acknowledged.clear();
    alertSite_->indicatorAcks.clear();
    alertSite_->beaconAssignments.clear();
    alertSite_->requestedAltitudes.clear();
  }
  archiveAvailable_ = false;
  consolidationLine_.clear();
  staffedTCPs_.clear();
  pendingDepartures_.clear();
  for (auto& channel : coordination_) channel.entries.clear();
  activeConditions_.clear();
  spcTones_.clear();
  readoutPlans_.clear();
  readoutTrack_.clear();
  trackText_.clear();
  traffic_.reset();
  ghostSelections_.clear();
  ghostHits_.clear();
  for (auto id : planTraces_) net::adsb::Service::shared().release(id);
  planTraces_.clear();
  listRows_.clear();
  vfrRows_.clear();
  vfrListInitialized_ = false;
  tabNumbers_.clear();
  suspendedLabels_->clear();
  atpa_.resetTracks();
  setTracks({});
}

QString STARSPane::suppressedCode(const net::RadarTrack& track) const {
  const auto it = alertSite_->mci.constFind(track.report.number);
  const auto& p = track.report.plan;
  if (it == alertSite_->mci.cend() || !p || track.pending || p->deleted ||
      p->suspended || it->since > trafficMs_ ||
      it->generation != track.firstMrtMs ||
      (!it->address.isEmpty() && !track.report.address.isEmpty() &&
       it->address != track.report.address) ||
      it->owner != track.owner || it->acid != p->acid || it->plan != p->sfpn)
    return {};
  if (it->code == allConflictCodes &&
      (track.report.frozen || track.report.status.startsWith("coast") ||
       p->ocr == "PENDING"))
    return {};
  return it->code;
}
bool STARSPane::localConflict(const ConflictPlayback::Pair& pair) const {
  const auto& tracks = traffic_.tracks();
  auto a = tracks.constFind(pair.first), b = tracks.constFind(pair.second);
  if (a == tracks.end() || b == tracks.end() || tcp_.isEmpty()) return false;
  if (suppressedCode(*a) == allConflictCodes ||
      suppressedCode(*b) == allConflictCodes)
    return false;
  if (!a->report.plan) std::swap(a, b);
  if (!a->report.plan) return false;
  if (!b->report.plan)
    return alertEnabled("MCI") && a->owner == tcp_ &&
           (b->report.beacon.isEmpty() ||
            suppressedCode(*a) != b->report.beacon);
  return alertEnabled("CA") && (a->owner == tcp_ || b->owner == tcp_);
}
bool STARSPane::conflictAudioWanted(Conflict kind) const {
  const auto& events = conflictPlayback_.events();
  for (auto it = events.begin(); it != events.end(); ++it)
    if (it->kind == kind && trafficMs_ >= it->sinceMs &&
        trafficMs_ - it->sinceMs < 1000LL * alertDuration_ &&
        localConflict(it.key()) &&
        alertSite_->conflictAck.value(it.key()) != *it)
      return true;
  return false;
}
void STARSPane::updateConflicts() {
  if (!archiveAvailable_ || !conflictPlayback_.available()) {
    conflictPlayback_.clear();
    return;
  }
  QMap<QString, int> volumes;
  for (auto it = atpa_.pairs().cbegin(); it != atpa_.pairs().cend(); ++it)
    volumes.insert(it.key(), it->volume);
  QMap<QString, QString> suppressed;
  for (auto it = alertSite_->mci.begin(); it != alertSite_->mci.end();) {
    auto t = traffic_.tracks().constFind(it.key());
    if (t == traffic_.tracks().end()) {
      if (it->code == allConflictCodes && trafficMs_ >= it->since)
        it = alertSite_->mci.erase(it);
      else
        ++it;
      continue;
    }
    const auto code = suppressedCode(*t);
    if (code.isEmpty() && trafficMs_ >= it->since)
      it = alertSite_->mci.erase(it);
    else {
      if (!code.isEmpty()) suppressed.insert(it.key(), code);
      ++it;
    }
  }
  conflictPlayback_.update(conflicts_, traffic_.tracks(), volumes, trafficMs_,
                           alertEnabled("CA"), alertEnabled("MCI"), suppressed);
}

void STARSPane::updateTraffic(const net::TaisCache& cache, qint64 ms) {
  if (ms < trafficMs_ || ms - trafficMs_ > net::Traffic::coastSeconds * 1000) {
    if (trafficMs_) {
      alertSite_->indicatorAcks.clear();
      alertSite_->beaconAssignments.clear();
      alertSite_->requestedAltitudes.clear();
    }
    conflictPlayback_.clear();
    if (alertSite_.use_count() <= 2) {
      alertSite_->mci.clear();
      alertSite_->conflictAck.clear();
    }
    readoutPlans_.clear();
    readoutTrack_.clear();
    trackText_.clear();
    fusion_.reset();
    spcTones_.clear();
    msawSync_.reset();
    msawApproaches_.clear();
    msawEvaluated_ = false;
    if (alertSite_.use_count() <= 2) alertSite_->lowAltitude.clear();
    atpa_.resetTracks();
    ghostSelections_.clear();
    ghostHits_.clear();
    vfrRows_.clear();
    vfrListInitialized_ = false;
    tabNumbers_.clear();
    pendingDepartures_.clear();
    for (auto& channel : coordination_) channel.entries.clear();
    suspendedLabels_->clear();
    minPair_ = {};
    minFirst_.clear();
    dwellTrack_.clear();
    selections_.clear();
  }
  trafficMs_ = ms;
  bool changed = traffic_.advance(
      cache, ms,
      fusion_.assisted() && fusion_.mode() != ReconstructionMode::Original
          ? &fusion_.recoveries()
          : nullptr,
      [&](const net::RadarTrack& track) {
        if (!track.report.plan || track.report.plan->suspended ||
            specialCondition(track.report.beacon).isEmpty())
          return false;
        const auto ack =
            alertSite_->acknowledged.constFind(track.report.number);
        return ack == alertSite_->acknowledged.cend() ||
               !ack->applies(track, ms);
      });
  changed |= traffic_.syncBeaconAssignments(alertSite_->beaconAssignments, ms);
  const bool wasAvailable = archiveAvailable_;
  archiveAvailable_ = cache.availableAt(ms / 1000) && traffic_.initialized();
  if (automaticConsolidation_ && (changed || wasAvailable != archiveAvailable_))
    updateConsolidation();
  atpa_.update(traffic_.tracks(), changed);
  if (changed && !readoutTrack_.isEmpty()) updateTrackReadout();
  if (changed || ms / 1000 != listSecond_ || archiveAvailable_ != wasAvailable)
    updateConflicts();
  updateMsaw(changed);
  const bool displayChanged = fusion_.update(
      fusion_.mode() == ReconstructionMode::Original
          ? net::TaisCache::Snapshots{}
          : cache.snapshots(),
      traffic_.fusionCandidates(), ms, prefs_.historyCount, changed);
  const auto revision =
      planTraces_.isEmpty() ? 0 : net::adsb::Service::shared().revision();
  const bool coordinationChanged = updateCoordination(cache);
  if (coordinationChanged || changed || ms / 1000 != listSecond_ ||
      revision != planTraceRevision_) {
    planTraceRevision_ = revision;
    listSecond_ = ms / 1000;
    updateListRows();
  }
  if (!changed) {
    if (displayChanged) {
      // Only positions move on a display tick. Ownership, pending commands and
      // tool membership continue to follow receipt-driven Traffic updates.
      for (auto it = tracks_.begin(); it != tracks_.end(); ++it) {
        const auto target = traffic_.tracks().constFind(it.key());
        if (target != traffic_.tracks().cend())
          it->location = displayPosition(*target);
      }
    }
    return;
  }
  pruneSelections();
  activeConditions_.clear();
  spcTones_.removeIf([&](auto it) {
    auto t = traffic_.tracks().constFind(it.key());
    return t == traffic_.tracks().cend() || t->firstMrtMs != it->generation ||
           t->beaconSinceMs != it->since ||
           trafficMs_ - it->since >= kSpcToneDurationMs;
  });
  QMap<QString, Track> tools;
  for (auto it = traffic_.tracks().cbegin(); it != traffic_.tracks().cend();
       ++it) {
    const auto& r = it->report;
    const auto code = specialCondition(r.beacon);
    if (!code.isEmpty()) {
      activeConditions_.insert(code);
      if (trafficMs_ - it->beaconSinceMs < kSpcToneDurationMs &&
          !spcTones_.contains(it.key())) {
        // The SPC itself forces a full block; evaluate eligibility without it.
        auto ordinary = *it;
        ordinary.report.beacon.clear();
        spcTones_.insert(it.key(), {it->firstMrtMs, it->beaconSinceMs,
                                    !r.plan || trackDatablock(ordinary).full});
      }
    }
    tools.insert(
        it.key(),
        {displayPosition(*it), r.plan ? r.plan->acid : QString{},
         r.plan ? r.plan->assignedBeacon : QString{}, r.speed, bool(r.plan)});
  }
  setTracks(std::move(tools));
}

bool STARSPane::spcAudioWanted(QSizeF size) const {
  const QRectF screenArea(QPointF(0, dcbHeight()),
                          QPointF(size.width(), size.height()));
  for (auto it = spcTones_.cbegin(); it != spcTones_.cend(); ++it) {
    if (!it->eligible || trafficMs_ < it->since ||
        trafficMs_ - it->since >= kSpcToneDurationMs)
      continue;
    const auto t = traffic_.tracks().constFind(it.key());
    if (t == traffic_.tracks().cend()) continue;
    const auto block = trackDatablock(*t);
    if (!block.visible || !block.showLeader) continue;
    if (!t->report.plan &&
        !screenArea.contains(screen(displayPosition(*t), size)))
      continue;
    if (!spcAcknowledged(*t)) return true;
  }
  return false;
}

bool STARSPane::filtered(const net::RadarTrack& track) const {
  if (!trackQuality_ || !archiveAvailable_ ||
      !fusion_.transient(track, trafficMs_) ||
      alertSite_->lowAltitude.contains(track.report.number))
    return false;
  const auto graphics = atpa_.display(track, prefs_);
  if (graphics.ring || graphics.manualCone || graphics.cone != AtpaStatus::None)
    return false;
  const auto& conflicts = conflictPlayback_.events();
  for (auto it = conflicts.cbegin(); it != conflicts.cend(); ++it)
    if (it.key().first == track.report.number ||
        it.key().second == track.report.number)
      return false;
  return true;
}

void STARSPane::drawTraffic(renderer::CmdBuffer& cb, const Fonts& fonts,
                            QSizeF size, float dpi) const {
  if (traffic_.tracks().isEmpty()) return;
  using namespace renderer;
  TextBuilder dots, targets;
  ColoredLinesBuilder leaders, ptls;
  TextBuilder outlines, symbols, text;
  const int ps = prefs_.charSize.positionSymbols,
            db = prefs_.charSize.datablocks;
  const auto& font = fonts.sizes[db];
  const auto projection = transformations(size);
  const auto screen = [&](QPointF location) {
    auto p = projection.screen(location);
    return PointVertex{float(p.x()), float(p.y())};
  };
  const auto snap = [](PointVertex p) -> PointVertex {
    return {std::round(p.x), std::round(p.y)};
  };
  const auto stamp = [](TextBuilder& builder, PointVertex center,
                        std::string_view glyph, RGB color) {
    builder.addText(Fonts::trackMasks(), glyph, center, {color.rgba()});
  };
  const float length =
      std::array{0, 17, 32, 47, 62, 77, 114, 152}[prefs_.leaderLength];
  constexpr float u = .70710678f;
  constexpr PointVertex directions[] = {{0, -1}, {u, -u}, {1, 0},  {u, u},
                                        {0, 1},  {-u, u}, {-1, 0}, {-u, -u}};
  for (const auto& target : traffic_.tracks()) {
    if (filtered(target)) continue;
    const auto& r = target.report;
    const auto position = displayPosition(target);
    const auto c = screen(position);
    const auto anchor = snap(c);
    const auto d = trackDatablock(target);
    const bool extent =
        !target.specialCoast && !r.frozen && !r.status.startsWith("coast");
    if (d.visible && prefs_.brightness.history > 0 && extent) {
      if (fusion_.mode() != ReconstructionMode::Original) {
        const auto* display = fusion_.display(r.number);
        const auto trail =
            display ? display->history : fusion_.history(r.number);
        for (qsizetype age = 0; age < trail.size(); ++age)
          stamp(dots, snap(screen(trail[age])), "H",
                colors::brightness(
                    palette_.TrackHistory[std::min<qsizetype>(age, 4)],
                    prefs_.brightness.history));
      } else {
        auto n = target.history.size();
        for (int age = 0; age < prefs_.historyCount; ++age) {
          const auto cutoff = r.mrtMs - 4500 * (age + 1);
          while (n > 0 && target.history[n - 1].time > cutoff) --n;
          if (!n) break;
          stamp(dots, snap(screen(target.history[--n].point)), "H",
                colors::brightness(palette_.TrackHistory[std::min(age, 4)],
                                   prefs_.brightness.history));
        }
      }
    }
    if (c.x < -300 || c.y < -220 || c.x > size.width() + 300 ||
        c.y > size.height() + 220)
      continue;
    const auto* fused = fusion_.display(r.number);
    const auto& velocity =
        fused && fused->velocity ? fused->velocity : r.velocity;
    if (extent && prefs_.ptlHalfMinutes && prefs_.brightness.lines &&
        velocity) {
      const auto selection = selections_.constFind(r.number);
      if (automaticPtl(target) ||
          (selection != selections_.cend() && selection->singlePtl)) {
        auto delta = *velocity * (prefs_.ptlHalfMinutes / 120.);
        if (fused && fused->velocity && r.velocity)
          delta *= r.speed / std::hypot(velocity->x(), velocity->y());
        const auto scale = radar::longitudeScaleFactorForLat(position.y());
        if (scale > 0 && !delta.isNull()) {
          const auto end =
              position + QPointF(delta.x() / (60 * scale), delta.y() / 60);
          ptls.addLineRGB(
              c, screen(end),
              colors::brightness(palette_.PTL, prefs_.brightness.lines));
        }
      }
    }
    if (extent && prefs_.brightness.primarySymbols)
      stamp(targets, anchor, "P",
            colors::brightness(palette_.TrackGeometry,
                               prefs_.brightness.primarySymbols));
    if (d.showSymbol) {
      const auto symbol = d.symbol.toStdString();
      const auto offset = fonts.positionSymbolOffset(ps, d.symbol);
      const PointVertex origin{anchor.x + offset.x(), anchor.y + offset.y()};
      outlines.addText(fonts.outlines[ps], symbol, origin,
                       {palette_.PositionSymbolOutline.rgba()});
      symbols.addText(fonts.sizes[ps], symbol, origin, {d.symbolColor.rgba()});
      if (!d.suspendedLabel.isEmpty()) {
        const float x = origin.x +
                        d.symbol.size() * fonts.sizes[ps].charSize().x +
                        datablockClearance;
        text.addText(font, d.suspendedLabel.toStdString(),
                     {x, anchor.y - .5f * font.lineHeight},
                     {d.symbolColor.rgba()});
      }
    }
    if (!d.visible) continue;
    const bool west = d.direction >= 4;
    const auto v = directions[d.direction];
    PointVertex end{c.x + v.x * length, c.y + v.y * length};
    if (length && d.showLeader) {
      // Intersect the leader ray with the square around the snapped symbol.
      const float norm = std::max(std::abs(v.x), std::abs(v.y));
      leaders.addLineRGB({anchor.x + leaderHalfExtent * v.x / norm,
                          anchor.y + leaderHalfExtent * v.y / norm},
                         end, d.leaderColor);
    }
    if (!length) end.x += west ? -10.5f : 10.5f;
    // Row 2 stays attached to the leader regardless of optional rows.
    const float primaryTop = end.y - datablockLift - .5f * font.lineHeight;
    for (int i = 0; i < 5; ++i) {
      const auto& row = d.rows[i];
      if (row.isEmpty()) continue;
      const bool mark = i == 2 && d.adsMark != Datablock::AdsMark::None;
      const auto width =
          row.size() + int(mark) + (i == d.alertRow ? d.alertSuffix.size() : 0);
      const float x =
          west ? end.x - datablockClearance - width * font.charSize().x
               : end.x + datablockClearance;
      const float y = primaryTop + (i - 2.f) * font.lineHeight;
      if (mark) {
        const auto glyph = d.adsMark == Datablock::AdsMark::Filled
                               ? "\x07"
                               : fonts.hollowAdsGlyph;
        text.addText(font, glyph, {x, y}, {d.color.rgba()});
      }
      if (i == 4 && d.fieldLength) {
        text.addText(font, row.left(d.fieldLength).toStdString(), {x, y},
                     {d.fieldColor.rgba()});
        text.addText(font, row.mid(d.fieldLength).toStdString(),
                     {x + d.fieldLength * font.charSize().x, y},
                     {d.color.rgba()});
        continue;
      }
      if (i == d.alertRow && !d.alertSuffix.isEmpty())
        text.addText(font, d.alertSuffix.toStdString(),
                     {x + row.size() * font.charSize().x, y},
                     {d.alertSuffixColor.rgba()});
      text.addText(font, row.toStdString(),
                   {x + (mark ? font.charSize().x : 0), y},
                   {(i == d.alertRow ? d.alertColor : d.color).rgba()});
    }
  }
  cb.loadProjectionMatrix(screenOrtho(size.width(), size.height()));
  cb.lineWidth(std::max(1.f, dpi));
  ptls.generateCommands(cb);
  dots.generateCommands(cb, fonts.trackTexture);
  targets.generateCommands(cb, fonts.trackTexture);
  cb.lineWidth(std::max(1.f, dpi));
  leaders.generateCommands(cb);
  outlines.generateCommands(cb, fonts.outlineTextures[ps]);
  symbols.generateCommands(cb, fonts.textures[ps]);
  text.generateCommands(cb, fonts.textures[db]);
}
}  // namespace stars
