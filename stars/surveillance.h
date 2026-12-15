#pragma once
#include <QtGlobal>
#include <algorithm>
#include <ranges>

namespace stars {
// Upper bound in an immutable sequence. Validate the cached bracket even
// after replacement, so a cursor never depends on a stale pointer or key.
struct ObservationCursor {
  qsizetype i = -1;
  template <class Sequence, class Time>
  qsizetype after(const Sequence& points, qint64 epoch, Time time) {
    auto n = qsizetype(points.size());
    if (i >= 0 && i <= n && (!i || time(points[i - 1]) <= epoch)) {
      for (int k = 0; k < 8 && i < n && time(points[i]) <= epoch; ++k) ++i;
      if (i == n || time(points[i]) > epoch) return i;
    }
    i = std::ranges::upper_bound(points, epoch, {}, time) - points.begin();
    return i;
  }
};
struct Surveillance {
  enum class End : quint8 {
    Successor,
    Horizon,
    Loading,
    Missing,
    Drop,
    Discontinuity
  };
  enum class Trace : quint8 {
    Unassociated,
    Unrequested,
    Absent,
    Unavailable,
    Pending,
    Invalid,
    Available
  };
  enum class Method : quint8 {
    Clamp,
    Hermite,
    Assisted,
    Recovery,
    Smoothed,
    Held,
    Raw
  };
  enum class Reject : quint8 {
    None,
    NoSuccessor,
    NoTrace,
    Validation,
    Duration,
    Identity,
    Barrier,
    NotIndexed
  };
  // Unix milliseconds. Zero denotes unavailable. Drop is distinct from
  // a coast/freeze boundary or the end of a loaded archive window.
  qint64 previous{}, next{}, receipt{}, before{}, after{}, drop{},
      dropReceipt{}, horizon{};
  enum class Barrier : quint8 {
    None,
    Coast,
    Freeze,
    Acquisition,
    Identity,
    Invalid
  };
  Barrier barrier = Barrier::None;
  qint64 barrierTime{}, barrierReceipt{};
  End end = End::Missing;
  Trace trace = Trace::Unassociated;
  Method method = Method::Clamp;
  Reject rejection = Reject::None;
};
}  // namespace stars
