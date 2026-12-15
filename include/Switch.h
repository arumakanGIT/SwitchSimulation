#ifndef SWITCH_H
#define SWITCH_H

#include "Port.h"
#include "ThreadPool.h"
#include "Types.h"
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

struct MacEntry {
  uint16_t portId;
  uint64_t lastSeenNs;
  bool isStatic = false;
};

enum class MirrorDirection { RX, TX, BOTH };

struct MirrorSession {
  uint16_t sourcePort;
  uint16_t monitorPort;
  MirrorDirection direction;
};

class Switch {
public:
  using ControlHandler =
      std::function<void(uint16_t inPortId, const ethFrame_t &frame)>;

  Switch(std::string name, MACAddress macAddr, uint16_t numPorts);
  ~Switch() = default;

  const std::string &getName() const { return name; }
  MACAddress getMACAddress() const { return macAddress; }

  Port &getPort(uint16_t portId);
  uint16_t getNumPorts() const { return static_cast<uint16_t>(ports.size()); }

  void addVlan(uint16_t vlanId);
  void removeVlan(uint16_t vlanId);
  bool hasVlan(uint16_t vlanId) const;

  void setMacAgingTime(uint64_t agingNs) { macAgingTimeNs = agingNs; }
  void ageMacTable(uint64_t nowNs);
  void flushMacTable(std::optional<uint16_t> vlanId = std::nullopt);
  const std::map<std::pair<uint16_t, MACAddress>, MacEntry> &
  getMacTable() const {
    return macTable;
  }

  void printMacTable() const;

  void addMirrorSession(uint16_t monitorPort, uint16_t sourcePort,
                        MirrorDirection dir);
  void clearMirrorSession(uint16_t monitorPort);

  void registerControlHandler(ControlProtocol proto, ControlHandler handler);

  void receiveFrame(uint16_t inPortId, ethFrame_t frame, uint64_t nowNs);

  using LoopbackCheckHandler = std::function<bool(uint16_t portId)>;

  void registerLoopbackCheckHandler(LoopbackCheckHandler handler) {
    loopbackCheckHandler = std::move(handler);
  }

  using LagLookupHandler =
      std::function<std::optional<uint16_t>(uint16_t portId)>;
  using LagMembersHandler =
      std::function<std::vector<uint16_t>(uint16_t lagId)>;

  void registerLagHandlers(LagLookupHandler lookup, LagMembersHandler members) {
    lagLookupHandler = std::move(lookup);
    lagMembersHandler = std::move(members);
  }

private:
  void replicateMirror(uint16_t portId, const ethFrame_t &frame,
                       MirrorDirection dir);
  void egressProcess(uint16_t targetPortId, ethFrame_t frame, uint16_t vlan);

  LagLookupHandler lagLookupHandler;
  LagMembersHandler lagMembersHandler;

  std::string name;
  MACAddress macAddress;
  std::vector<Port> ports;

  std::set<uint16_t> activeVlans = {1};
  std::map<std::pair<uint16_t /*VLAN*/, MACAddress>, MacEntry> macTable;
  uint64_t macAgingTimeNs = 300'000'000'000ULL;

  std::vector<MirrorSession> mirrorSessions;
  std::unordered_map<ControlProtocol, ControlHandler> controlHandlers;

  mutable std::mutex tableMtx;
  mutable std::mutex mirrorMtx;
  ThreadPool txPool{4};

  LoopbackCheckHandler loopbackCheckHandler;
};

#endif // SWITCH_H
