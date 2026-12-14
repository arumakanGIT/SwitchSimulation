#ifndef TYPES_H
#define TYPES_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

struct MACAddress {
  uint8_t bytes[6];

  std::string toString() const {
    char buffer[18];
    snprintf(buffer, sizeof(buffer), "%02x:%02x:%02x:%02x:%02x:%02x", bytes[0],
             bytes[1], bytes[2], bytes[3], bytes[4], bytes[5]);
    return std::string(buffer);
  }

  bool operator==(const MACAddress &other) const {
    for (int i = 0; i < 6; ++i) {
      if (bytes[i] != other.bytes[i]) {
        return false;
      }
    }
    return true;
  }

  bool operator!=(const MACAddress &other) const { return !(*this == other); }

  bool operator<(const MACAddress &other) const {
    for (int i = 0; i < 6; ++i) {
      if (bytes[i] < other.bytes[i]) {
        return true;
      } else if (bytes[i] > other.bytes[i]) {
        return false;
      }
    }
    return false;
  }
};

enum class ControlProtocol {
  LOOP_DETECT,
  LACP,
  RSTP,
  MSTP,
  ERPS,
  PTP,
  EOAM,
  OAM,

  Y1731,

  ARP,
  IP,
  TCP,
  UDP,

  NONE
};

struct ethFrame_t {
  //-----------------------------
  // 1. Default Parameters

  MACAddress src;
  MACAddress dst;
  uint16_t ethertype;
  ControlProtocol controlProtocol = ControlProtocol::NONE;

  //-----------------------------
  // 2. VLAN

  std::optional<uint16_t> vlan_id; // 12 bit
  uint8_t pcp;                     // 3 bit

  //-----------------------------
  // 3. payload

  uint64_t size;
  std::string payload;

  //-----------------------------
  // 4. Meta Data

  uint64_t ingressTime = 0;
  uint64_t egressTime = 0;
  int64_t correctionField = 0;

  //-----------------------------

  bool isBroadcast() const {
    return (dst == MACAddress({0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}));
  }
};

#endif // TYPES_H