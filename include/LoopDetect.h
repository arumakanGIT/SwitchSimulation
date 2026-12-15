#ifndef LOOPDETECT_H
#define LOOPDETECT_H

#include "Switch.h"
#include "Types.h"
#include <cstdint>
#include <mutex>
#include <vector>

constexpr uint16_t LOOP_DETECT_ETHERTYPE = 0x9000;
constexpr MACAddress MULTICAST = {{0x01, 0x80, 0xc2, 00, 00, 0xff}};

struct LoopDetectPdu {
  MACAddress originMac;
  uint16_t originPortId = 0;
  uint16_t vlanId = 1;
  uint32_t sequence = 0;

  static std::optional<LoopDetectPdu> deserialize(const std::string &data);
  std::string serialize() const;
};

struct LoopPortState {
  bool enable = false;
  bool loopBlocked = false;
  uint64_t lastLoopDetectedNs = 0;
  uint64_t txProbes = 0;
  uint64_t rxSelfLoops = 0;
  uint16_t lastLoopPort = 0;
};

class LoopDetect {
public:
  explicit LoopDetect(Switch &sw);

  void enablePort(uint16_t portId);
  void disablePort(uint16_t portId);
  void enableAll();
  void disableAll();
  bool isPortEnable(uint16_t portId) const;

  void setTxIntervalMs(uint64_t ms = 1000);
  void setRecoveryTimeoutMs(uint64_t ms = 5000);

  void onReceiveFrame(uint16_t inPortId, const ethFrame_t &frame);
  void tick(uint64_t nowNs);

  void printStatus() const;

private:
  void sendProbesLocked(uint64_t nowNs);
  void checkRecoveryLocked(uint64_t nowNs);
  void relayFrameLocked(uint16_t inPortId, const ethFrame_t &frame,
                        uint16_t vlan);

  Switch &sw;
  mutable std::mutex mtx;
  std::vector<LoopPortState> portsState;
  uint64_t txIntervalNs = 1'000'000'00000ULL;
  uint64_t recoveryTimeoutNs = 5'000'000'00000ULL;
  uint64_t lastTxTimeNs = 0;
  uint32_t seqCounter = 1;
};

#endif // LOOPDETECT_H