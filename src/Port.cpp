#include "Port.h"
#include <algorithm>
#include <cstdint>
#include <optional>

constexpr size_t MAX_QUEUE_SIZE_LIMIT = 64;

Port::Port(uint16_t id, uint16_t pvid, PortMode mode, MACAddress macAddr)
    : id(id), macAddress(macAddr), mode(mode), pvid(pvid) {
  if (mode == PortMode::ACCESS) {
    configureACCESS(pvid);
  } else {
    vlans = {pvid};
    untaggedVlans = {pvid};
  }
}

bool Port::isVlanAllowed(uint16_t vlanId) const {
  return vlans.find(vlanId) != vlans.end();
}

bool Port::tagOnEgress(uint16_t vlanId) const {
  switch (mode) {
  case PortMode::ACCESS:
    return false;
  case PortMode::HYBRID:
  case PortMode::TRUNK:
    return untaggedVlans.find(vlanId) == untaggedVlans.end();
  default:
    return false;
  }
}

void Port::configureACCESS(uint16_t newPvid) {
  mode = PortMode::ACCESS;
  pvid = newPvid;
  vlans = {newPvid};
  untaggedVlans = {newPvid};
}

void Port::configureTRUNK(uint16_t nativeVlan,
                          const std::set<uint16_t> &allowed, bool tagNative) {
  mode = PortMode::TRUNK;
  pvid = nativeVlan;
  vlans = allowed;
  vlans.insert(nativeVlan);

  untaggedVlans.clear();
  if (!tagNative) {
    untaggedVlans.insert(nativeVlan);
  }
}

void Port::configureHYBRID(uint16_t newPvid, const std::set<uint16_t> &tagged,
                           const std::set<uint16_t> &untagged) {
  mode = PortMode::HYBRID;
  pvid = newPvid;

  vlans.clear();
  vlans.insert(tagged.begin(), tagged.end());
  vlans.insert(untagged.begin(), untagged.end());
  vlans.insert(newPvid);

  untaggedVlans = untagged;
}

bool Port::enqueue(ethFrame_t frame) {
  std::lock_guard<std::mutex> lock(*queueMtx);
  if (!isEnable) {
    state.droppedState++;
    return false;
  }

  if (frame.pcp > 7) {
    frame.pcp = 7;
  }

  if (queues[frame.pcp].size() >= MAX_QUEUE_SIZE_LIMIT) {
    state.droppedQueueFull++;
    return false;
  }

  queues[frame.pcp].push_back(std::move(frame));
  return true;
}

bool Port::hasPendingEgress() const {
  std::lock_guard<std::mutex> lock(*queueMtx);
  for (const auto &q : queues) {
    if (!q.empty()) {
      return true;
    }
  }
  return false;
}

std::optional<ethFrame_t> Port::dequeue() {
  std::lock_guard<std::mutex> lock(*queueMtx);
  if (!isEnable) {
    return std::nullopt;
  }

  if (bitmask > 0) {
    for (int i = 7; i >= 0; --i) {
      if ((bitmask >> i) & 0x1) {
        if (!queues[i].empty()) {
          ethFrame_t frame = std::move(queues[i].front());
          queues[i].pop_front();
          state.txFrames++;
          state.txBytes += frame.size;
          return frame;
        }
      }
    }
  }

  for (int step = 0; step < 16; ++step) {
    int q = cursor;
    bool isSp = ((bitmask >> q) & 0x1) != 0;

    if (!isSp && !queues[q].empty() && deficit[q] > 0) {
      ethFrame_t frame = std::move(queues[q].front());
      queues[q].pop_front();

      deficit[q]--;
      state.txFrames++;
      state.txBytes += frame.size;

      if (deficit[q] == 0) {
        cursor = (cursor == 0) ? 7 : (cursor - 1);
      }

      return frame;
    }

    cursor = (cursor == 0) ? 7 : (cursor - 1);

    if (step == 7) {
      deficit = w;
    }
  }

  return std::nullopt;
}

void Port::setIngressRateLimit(uint64_t pps) {
  ingressRateLimitPps = pps;
  policerTokens = static_cast<double>(pps);
  lastPolicerUpdateNs = 0;
}

bool Port::checkIngressPolicer(uint64_t nowNs) {
  if (ingressRateLimitPps == 0) {
    return true;
  }

  if (lastPolicerUpdateNs == 0) {
    lastPolicerUpdateNs = nowNs;
    policerTokens = static_cast<double>(ingressRateLimitPps);
  } else if (nowNs > lastPolicerUpdateNs) {
    double elapsedSec = static_cast<double>(nowNs - lastPolicerUpdateNs) / 1e9;
    policerTokens = std::min(static_cast<double>(ingressRateLimitPps),
                             policerTokens + elapsedSec * ingressRateLimitPps);
    lastPolicerUpdateNs = nowNs;
  }

  if (policerTokens >= 1.0) {
    policerTokens -= 1.0;
    return true;
  }

  state.droppedPolicer++;
  return false;
}

void Port::setForwardingState(ForwardingState st) { fw_state = st; }

void Port::Disable() {
  std::lock_guard<std::mutex> lock(*queueMtx);
  isEnable = false;
  for (auto &q : queues) {
    q.clear();
  }
}
