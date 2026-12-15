#ifndef LACP_H
#define LACP_H

#include "Switch.h"
#include "Types.h"
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

constexpr MACAddress LACP_MULTICAST = {{0x01, 0x80, 0xc2, 0x00, 0x00, 0x02}};
constexpr uint16_t LACP_ETHERTYPE = 0x8809;
constexpr uint8_t LACP_SUBTYPE = 0x01;
constexpr uint8_t LACP_VERSION = 0x01;

enum class LacpFlag : uint8_t {
  NONE = 0,
  ACTIVITY = (1 << 0),
  TIMEOUT = (1 << 1),
  AGGREGATION = (1 << 2),
  SYNC = (1 << 3),
  COLLECTING = (1 << 4),
  DISTRIBUTING = (1 << 5)
};

inline constexpr uint8_t lacpFlagMask(LacpFlag f) {
  return static_cast<uint8_t>(f);
}

struct LacpPortInfo {
  uint16_t systemPriority = 32768;
  MACAddress systemMac{};
  uint16_t key = 0;
  uint16_t portPriority = 32768;
  uint16_t portNumber = 0;
  uint8_t state = 0;
};

struct LacpPdu {
  uint8_t subtype = LACP_SUBTYPE;
  uint8_t version = LACP_VERSION;
  LacpPortInfo actor{};
  LacpPortInfo partner{};

  std::string serialize() const;
  static std::optional<LacpPdu> deserialize(const std::string &data);
};

struct LacpPortState {
  bool enabled = false;
  uint16_t lagId = 0;
  bool activeMode = true;
  uint16_t portPriority = 32768;
  bool isStandby = false;

  uint8_t actorState = 0;

  bool hasPartner = false;
  LacpPortInfo partner{};

  uint64_t lastRxTimeNs = 0;
  uint64_t txCount = 0;
  uint64_t rxCount = 0;
};

class LacpEngine {
public:
  explicit LacpEngine(Switch &sw);

  void addPortToLag(uint16_t portId, uint16_t lagId, bool active = true,
                    uint16_t priority = 32768);
  void removePortFromLag(uint16_t portId);

  void setLagMaxActive(uint16_t lagId, uint16_t maxActive);

  void setPortPriority(uint16_t portId, uint16_t priority);

  std::optional<uint16_t> getActiveLagForPort(uint16_t portId) const;
  std::vector<uint16_t> getDistributingPorts(uint16_t lagId) const;

  void onReceiveFrame(uint16_t inPortId, const ethFrame_t &frame);
  void tick(uint64_t nowNs);

  void printStatus() const;

private:
  void evaluateLagGroupLocked(uint16_t lagId, uint64_t nowNs);
  void sendLacpPduLocked(uint16_t portId, uint64_t nowNs);
  void checkTimeoutsLocked(uint64_t nowNs);

  Switch &sw;
  mutable std::mutex mtx;
  std::vector<LacpPortState> portsState;
  std::map<uint16_t, uint16_t> lagMaxActiveMap;

  uint16_t systemPriority = 32768;
  uint64_t fastTxIntervalNs = 1'000'000'0000ULL;
  uint64_t shortTimeoutNs = 3'000'000'0000ULL;
  uint64_t lastTxTimeNs = 0;
};

#endif // LACP_H