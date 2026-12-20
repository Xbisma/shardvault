// Heartbeat bookkeeping for the coordinator. The clock is passed in by the caller
// (seconds), so the logic can be unit-tested without MPI or real waiting.
#pragma once

#include <vector>

namespace shardvault {

class HealthTracker {
 public:
  // world_size includes the coordinator (rank 0); storage nodes are ranks 1..world_size-1.
  HealthTracker(int world_size, double timeout_s)
      : timeout_(timeout_s), last_seen_(world_size, 0.0), alive_(world_size, false) {}

  // Every node starts alive with a full timeout as grace period.
  void start(double now) {
    for (std::size_t r = 1; r < alive_.size(); ++r) {
      alive_[r] = true;
      last_seen_[r] = now;
    }
  }

  // Returns true if the node was dead and has just come back.
  bool heartbeat(int rank, double now) {
    if (!valid(rank)) return false;
    bool revived = !alive_[rank];
    alive_[rank] = true;
    last_seen_[rank] = now;
    return revived;
  }

  // Planned power-off: the node is known to be gone, so it is marked dead at once (no
  // 3 s wait). Returns true if it was alive. A later heartbeat revives it as usual.
  bool set_dead(int rank) {
    if (!valid(rank) || !alive_[rank]) return false;
    alive_[rank] = false;
    return true;
  }

  // Marks nodes that have been silent for MORE than the timeout as dead and returns
  // the ranks that changed from alive to dead in this call.
  std::vector<int> check(double now) {
    std::vector<int> died;
    for (std::size_t r = 1; r < alive_.size(); ++r) {
      if (alive_[r] && now - last_seen_[r] > timeout_) {
        alive_[r] = false;
        died.push_back(static_cast<int>(r));
      }
    }
    return died;
  }

  // The coordinator itself was not looking (machine stall, long block): the silence it measured is its
  // own blindness, not the nodes'. Every live node gets a fresh timeout from `now`; dead nodes stay dead
  // and a clock never moves backwards.
  void forgive(double now) {
    for (std::size_t r = 1; r < alive_.size(); ++r)
      if (alive_[r] && last_seen_[r] < now) last_seen_[r] = now;
  }

  bool alive(int rank) const { return valid(rank) && alive_[rank]; }
  double age(int rank, double now) const { return valid(rank) ? now - last_seen_[rank] : 0.0; }
  int world_size() const { return static_cast<int>(alive_.size()); }

 private:
  bool valid(int rank) const { return rank >= 1 && rank < static_cast<int>(alive_.size()); }

  double timeout_;
  std::vector<double> last_seen_;
  std::vector<char> alive_;
};

}  // namespace shardvault
