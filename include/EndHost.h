#ifndef ENDHOST_H
#define ENDHOST_H

#include "Types.h"
#include <cstdint>
#include <linux/if_ether.h>
#include <optional>
#include <string>

struct EndHostCounter {
  uint64_t txFrames = 0;
  uint64_t rxFrames = 0;
  uint64_t txBytes = 0;
  uint64_t rxBytes = 0;
};

class EndHost {
public:
  EndHost(std::string name, MACAddress macAddress)
      : macAddress(macAddress), name(std::move(name)) {}
  ~EndHost() = default;

  ethFrame_t
  createFrame(MACAddress dst, std::string data, uint16_t ethertype = ETH_P_IP,
              ControlProtocol controlProtocol = ControlProtocol::NONE,
              std::optional<uint16_t> vlan_id = std::nullopt, uint8_t pcp = 0);

  ethFrame_t createPingFrame(MACAddress dst, uint8_t pcp = 0);

  std::optional<ethFrame_t> receiveFrame(const ethFrame_t &frame,
                                         uint64_t nowNs);

  void setDefaultVlan(std::optional<uint16_t> vlanId) { vlan = vlanId; }
  std::optional<uint16_t> getDefaultVlan() const { return vlan; }

  // ----------------------------------

  const std::string &getName() const { return name; }
  MACAddress getMACAddress() const { return macAddress; }

  const EndHostCounter &getCounter() const { return endCounter; }
  EndHostCounter &counter() { return endCounter; }

private:
  MACAddress macAddress;
  std::string name;
  std::optional<uint16_t> vlan = std::nullopt;

  EndHostCounter endCounter;
};

#endif // ENDHOST_H