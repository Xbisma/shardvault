// Load-shedding schedule: pure logic (no MPI, no clock). Every function takes the time as a
// parameter, in wall-clock seconds, so it can be unit-tested without waiting.
// The list is stored in <data-dir>/schedule.json so it survives a restart.
#pragma once

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "json.hpp"  // nlohmann/json, vendored in core/third_party

namespace shardvault {

struct PowerCut {
  int id = 0;
  int zone = 0;           // 0 = A, 1 = B, 2 = C
  double start = 0;       // wall-clock seconds when the zone loses power
  double duration = 0;    // seconds without power
  double end() const { return start + duration; }
};

enum class ZoneState {
  kOn,       // powered, no cut within the lead time
  kLeaving,  // powered, but a cut starts within the lead time
  kOff,      // without power
};

class Schedule {
 public:
  // Returns the id of the new cut.
  int add(int zone, double start, double duration) {
    PowerCut c;
    c.id = next_id_++;
    c.zone = zone;
    c.start = start;
    c.duration = duration;
    cuts_.push_back(c);
    return c.id;
  }

  bool remove(int id) {
    auto it = std::remove_if(cuts_.begin(), cuts_.end(), [&](const PowerCut& c) { return c.id == id; });
    if (it == cuts_.end()) return false;
    cuts_.erase(it, cuts_.end());
    return true;
  }

  // Ends every cut of `zone` that is running at `now` (power returns now). Returns how many.
  int stop(int zone, double now) {
    int n = 0;
    for (auto& c : cuts_) {
      if (c.zone == zone && c.start <= now && now < c.end()) {
        c.duration = now - c.start;
        ++n;
      }
    }
    cuts_.erase(std::remove_if(cuts_.begin(), cuts_.end(),
                               [](const PowerCut& c) { return c.duration <= 0; }),
                cuts_.end());
    return n;
  }

  void clear() { cuts_.clear(); }
  const std::vector<PowerCut>& list() const { return cuts_; }
  const PowerCut* find(int id) const {
    for (const auto& c : cuts_)
      if (c.id == id) return &c;
    return nullptr;
  }

  // Forget cuts that ended before `time`.
  void prune(double time) {
    cuts_.erase(std::remove_if(cuts_.begin(), cuts_.end(),
                               [&](const PowerCut& c) { return c.end() < time; }),
                cuts_.end());
  }

  // The zone has power: no cut covers `now` (a cut covers [start, start + duration)).
  bool powered(int zone, double now) const {
    for (const auto& c : cuts_)
      if (c.zone == zone && c.start <= now && now < c.end()) return false;
    return true;
  }

  // on / leaving / off. A zone is `leaving` from (start - lead) until start.
  ZoneState zone_state(int zone, double now, double lead) const {
    if (!powered(zone, now)) return ZoneState::kOff;
    for (const auto& c : cuts_)
      if (c.zone == zone && c.start - lead <= now && now < c.start) return ZoneState::kLeaving;
    return ZoneState::kOn;
  }

  // The next moment after `now` when some zone changes state, if any.
  std::optional<double> next_event(double now, double lead) const {
    std::optional<double> best;
    auto consider = [&](double t) {
      if (t > now && (!best || t < *best)) best = t;
    };
    for (const auto& c : cuts_) {
      consider(c.start - lead);
      consider(c.start);
      consider(c.end());
    }
    return best;
  }

  // True if at some moment no zone has power (the system cannot keep running then).
  // Such a period always begins at the start of some cut, so those instants are enough.
  bool has_total_blackout(int zones) const {
    for (const auto& c : cuts_) {
      bool all_off = true;
      for (int z = 0; z < zones && all_off; ++z) all_off = !powered(z, c.start);
      if (all_off && c.duration > 0) return true;
    }
    return false;
  }

  // ---- persistence (atomic: temp file + rename)
  bool save(const std::string& path) const {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& c : cuts_)
      arr.push_back({{"id", c.id}, {"zone", c.zone}, {"start", c.start}, {"duration", c.duration}});
    nlohmann::json j = {{"next_id", next_id_}, {"cuts", arr}};
    const std::string tmp = path + ".tmp";
    {
      std::ofstream out(tmp, std::ios::trunc);
      if (!out) return false;
      out << j.dump(1);
      if (!out) return false;
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    return !ec;
  }

  // Replaces the current list with the file's content. Returns false (and leaves the
  // schedule empty) if the file is missing or damaged.
  bool load(const std::string& path) {
    cuts_.clear();
    next_id_ = 1;
    std::ifstream in(path);
    if (!in) return false;
    try {
      nlohmann::json j = nlohmann::json::parse(in);
      for (const auto& e : j.at("cuts")) {
        PowerCut c;
        c.id = e.at("id");
        c.zone = e.at("zone");
        c.start = e.at("start");
        c.duration = e.at("duration");
        cuts_.push_back(c);
        next_id_ = std::max(next_id_, c.id + 1);
      }
      next_id_ = std::max<int>(next_id_, j.value("next_id", 1));
      return true;
    } catch (const std::exception&) {
      cuts_.clear();
      next_id_ = 1;
      return false;
    }
  }

 private:
  std::vector<PowerCut> cuts_;
  int next_id_ = 1;
};

}  // namespace shardvault
