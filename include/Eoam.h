#ifndef EOAM_H
#define EOAM_H

#include "Switch.h"
#include "Types.h"
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

constexpr MACAddress EOAM_MULTICAST = {{0x01, 0x80, 0xc2, 0x00, 0x00, 0x02}};
constexpr uint16_t EOAM_ETHERTYPE = 0x8809;
constexpr uint8_t EOAM_SUBTYPE = 0x03;

enum class EoamCode : uint8_t {
  INFO = 0x00,
  EVENT_NOTIFICATION = 0x01,
  LOOPBACK_CONTROL = 0x04
};

enum class EoamFlags : uint16_t {
  NONE = 0,
  LINK_FAULT = (1 << 0),
  DYING_GASP = (1 << 1),
  CRITICAL_EVENT = (1 << 2)
};

inline constexpr uint16_t eoamFlagMask(EoamFlags flag) {
  return static_cast<uint16_t>(flag);
}

enum class EoamState {
  DISABLED,
  FAULT,
  ACTIVE_SEND_LOCAL,
  SEND_LOCAL_REMOTE,
  SEND_LOCAL_REMOTE_OK
};

struct EoamPdu {
  uint8_t subtype = EOAM_SUBTYPE;
  uint16_t flags = 0;
  EoamCode code = EoamCode::INFO;

  MACAddress localMac{};
  uint8_t localState = 0;
  uint8_t loopBackMode = 0;

  bool hasRemote = false;
  MACAddress remoteMac{};
  uint8_t remoteState = 0;

  uint8_t loopBackCmd = 0;

  uint32_t sequence = 0;

  std::string serialize() const;
  static std::optional<EoamPdu> deserialize(const std::string &data);
};

struct EoamPortState {
  bool enabled = false;
  EoamState state = EoamState::DISABLED;

  uint16_t localFlags = 0;

  bool remoteLoopbackEnabled = false;
  bool peerInLoopback = false;

  bool hasPeer = false;
  MACAddress peerMac{};
  uint16_t peerFlags = 0;

  uint64_t lastRxTimeNs = 0;
  uint64_t txCount = 0;
  uint64_t rxCount = 0;
};

class Eoam {
public:
  explicit Eoam(Switch &sw);

  void enablePort(uint16_t portId);
  void disablePort(uint16_t portId);
  void enableAll();
  void disableAll();

  void setLinkFault(uint16_t portId, bool fault);
  void sendDyingGasp(uint16_t portId);
  void setRemoteLoopback(uint16_t portId, bool enable);

  void onReceiveFrame(uint16_t inPortId, const ethFrame_t &frame);
  void tick(uint64_t nowNs);

  void printStatus() const;

  bool isRemoteLoopbackActive(uint16_t portId) const;

private:
  void sendInfoPduLocked(uint16_t portId, uint16_t extraFlags = 0);
  void checkTimeoutsLocked(uint64_t nowNs);

  Switch &sw;
  mutable std::mutex mtx;
  std::vector<EoamPortState> portsState;

  uint64_t txIntervalNs = 1'000'000'00000ULL;
  uint64_t linkLostTimeoutNs = 5'000'000'00000ULL;
  uint64_t lastTxTimeNs = 0;
  uint32_t seqCounter = 1;
};

#endif // EOAM_H