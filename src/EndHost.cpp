#include "EndHost.h"
#include "Types.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <optional>

ethFrame_t EndHost::createFrame(MACAddress dst, std::string data,
                                uint16_t ethertype,
                                ControlProtocol controlProtocol,
                                std::optional<uint16_t> vlan_id, uint8_t pcp) {

  uint64_t framSize =
      std::max<uint64_t>(64, static_cast<uint64_t>(data.size() + 18));

  ethFrame_t frame{macAddress,
                   dst,
                   ethertype,
                   controlProtocol,
                   vlan_id.has_value() ? vlan_id.value() : vlan,
                   pcp,
                   framSize,
                   data};

  endCounter.txFrames++;
  endCounter.txBytes += framSize;

  return frame;
}

ethFrame_t EndHost::createPingFrame(MACAddress dst, uint8_t pcp) {
  return createFrame(dst, "PING_REQ", ETH_P_IP, ControlProtocol::NONE,
                     std::nullopt, pcp);
}

std::optional<ethFrame_t> EndHost::receiveFrame(const ethFrame_t &frame,
                                                uint64_t nowNs) {

  if (frame.dst != macAddress && !frame.isBroadcast()) {
    printf("endHost(%s)::receiveFrame()::%lu, receive a frame but frame was't "
           "for me \n",
           name.c_str(), nowNs);
    return std::nullopt;
  }

  endCounter.rxBytes += frame.size;
  endCounter.rxFrames++;

  if (frame.payload == "PING_REQ") {
    printf("endHost(%s)::receiveFrame()::%lu receive PING REQ\n", name.c_str(),
           nowNs);
    return createFrame(frame.src, "PING_REPLY", ETH_P_IP, ControlProtocol::NONE,
                       frame.vlan_id, frame.pcp);
  }

  if (frame.payload == "PING_REPLY") {
    printf("EndHost::receiveFrame()::%lu, PING completed", nowNs);
  }

  printf("EndHost::receiveFrame() , receive frame. payload = %s\n",
         frame.payload.c_str());

  return std::nullopt;
}