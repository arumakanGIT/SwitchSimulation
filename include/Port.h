#ifndef PORT_H
#define PORT_H

#include "Types.h"
#include <array>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <set>

enum class ForwardingState { BLOCKING, FORWARDING, LEARNING };

enum class PortMode { HYBRID, ACCESS, TRUNK };

struct PortCounter {
  uint64_t rxFrames = 0;
  uint64_t txFrames = 0;
  uint64_t rxBytes = 0;
  uint64_t txBytes = 0;

  uint64_t droppedVlan = 0;
  uint64_t droppedState = 0;
  uint64_t droppedPolicer = 0;
  uint64_t droppedQueueFull = 0;
};

class Port {
public:
  Port(uint16_t id, uint16_t pvid, PortMode mode, MACAddress macAddr);
  ~Port() = default;
  Port(Port &&) noexcept = default;
  Port &operator=(Port &&) noexcept = default;

  bool isVlanAllowed(uint16_t vlanId) const;
  bool tagOnEgress(uint16_t vlanId) const;

  void configureACCESS(uint16_t newPvid);
  void configureTRUNK(uint16_t nativeVlan, const std::set<uint16_t> &allowed,
                      bool tagNative = false);
  void configureHYBRID(uint16_t newPvid, const std::set<uint16_t> &tagged,
                       const std::set<uint16_t> &untagged);

  bool enqueue(ethFrame_t frame);
  std::optional<ethFrame_t> dequeue();
  bool hasPendingEgress() const;

  void setIngressRateLimit(uint64_t pps);
  bool checkIngressPolicer(uint64_t nowNs);

  void setForwardingState(ForwardingState fw_state);
  void setLagId(std::optional<uint16_t> id) { lagId = id; }
  void setID(uint16_t newId) { id = newId; }
  void setMACADDRESS(MACAddress macAddr) { macAddress = macAddr; }

  void Enable() { isEnable = true; }
  void Disable();

  // Getters

  bool isUp() const { return isEnable; }

  ForwardingState getForwardingState() const { return fw_state; }
  static const char *forwardingStateStr(ForwardingState s) {
    switch (s) {
    case ForwardingState::BLOCKING:
      return "BLOCKING";
    case ForwardingState::LEARNING:
      return "LEARNING";
    case ForwardingState::FORWARDING:
      return "FORWARDING";
    }
    return "UNKNOWN";
  }
  std::optional<uint16_t> getLagId() const { return lagId; }
  uint16_t getId() const { return id; }
  MACAddress getMACAddress() const { return macAddress; }
  PortMode getPortMode() const { return mode; }
  uint16_t getPVID() const { return pvid; }
  const std::set<uint16_t> &getUntaggedVlans() const { return untaggedVlans; }
  const std::set<uint16_t> &getVLANs() const { return vlans; }

  PortCounter &counters() { return state; }
  const PortCounter &getCounter() const { return state; }

private:
  uint16_t id;
  MACAddress macAddress;
  bool isEnable = true;

  ForwardingState fw_state = ForwardingState::FORWARDING;
  std::optional<uint16_t> lagId = std::nullopt;
  PortMode mode = PortMode::ACCESS;

  // VLAN

  uint16_t pvid = 1;
  std::set<uint16_t> untaggedVlans = {1};
  std::set<uint16_t> vlans = {1};

  PortCounter state;

  // Queue

  std::array<uint16_t, 8> w = {1, 2, 4, 8, 16, 32, 64, 128};
  std::array<uint16_t, 8> deficit = w;
  uint8_t cursor = 5;
  uint8_t bitmask = 0xC0;

  std::array<std::deque<ethFrame_t>, 8> queues;
  mutable std::unique_ptr<std::mutex> queueMtx = std::make_unique<std::mutex>();

  uint64_t ingressRateLimitPps = 0;
  double policerTokens = 0.0;
  uint64_t lastPolicerUpdateNs = 0;
};

#endif // PORT_H
