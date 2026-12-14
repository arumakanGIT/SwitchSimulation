#ifndef SIMULATOR_H
#define SIMULATOR_H

#include "EndHost.h"
#include "Switch.h"
#include "Types.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <queue>
#include <string>
#include <unordered_map>
#include <vector>

struct EndPoint {
  bool isSwitch = true;
  std::string name;
  uint16_t portId = 0;

  bool operator==(const EndPoint &other) const {
    return isSwitch == other.isSwitch && name == other.name &&
           portId == other.portId;
  }
};

struct Link {
  EndPoint a;
  EndPoint b;
  bool isUp = true;
  uint64_t delayNs = 100;
};

struct SimEvent {
  uint64_t executeAtNs;
  uint64_t sequenceId;
  std::function<void()> action;

  bool operator>(const SimEvent &other) const {
    if (executeAtNs != other.executeAtNs) {
      return executeAtNs > other.executeAtNs;
    }
    return sequenceId > other.sequenceId;
  }
};

class Simulator {
public:
  Simulator() = default;
  ~Simulator() = default;

  Switch &addSwitch(const std::string &name, MACAddress mac, uint16_t numPorts);
  EndHost &addHost(const std::string &name, MACAddress mac);

  Switch &getSwitch(const std::string &name);
  EndHost &getHost(const std::string &name);

  void connect(const EndPoint &a, const EndPoint &b, uint64_t delayNs = 100);
  void setLinkUp(const EndPoint &ep, bool up);

  uint64_t now() const { return currentTime; }
  void scheduleAfter(uint64_t delayNs, std::function<void()> action);
  void step(uint64_t deltaNs);

  void sendFromHost(const std::string &hostName, ethFrame_t frame);

private:
  void drainAllSwitchQueues();
  void deliverToEndPoint(const EndPoint &dst, ethFrame_t frame);
  const Link *findLinkFor(const EndPoint &ep) const;

  uint64_t currentTime = 0;
  uint64_t nextSeqId = 1;

  std::unordered_map<std::string, std::unique_ptr<Switch>> switches;
  std::unordered_map<std::string, std::unique_ptr<EndHost>> hosts;
  std::vector<Link> links;

  std::priority_queue<SimEvent, std::vector<SimEvent>, std::greater<SimEvent>>
      eventQueue;
};

#endif // SIMULATOR_H