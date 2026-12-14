#include "Switch.h"
#include "Logger.hpp"
#include "Port.h"
#include "Types.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fcntl.h>
#include <optional>
#include <stdexcept>
#include <utility>

Switch::Switch(std::string name, MACAddress macAddr, uint16_t numPorts)
    : name(std::move(name)), macAddress(macAddr) {
  ports.reserve(numPorts);

  for (uint16_t i = 1; i <= numPorts; i++) {
    MACAddress portMacAddr = macAddr;
    portMacAddr.bytes[5] = i;
    ports.emplace_back(i, 1, PortMode::ACCESS, portMacAddr);
  }
}

Port &Switch::getPort(uint16_t portId) {
  if (portId <= 0 || portId > ports.size()) {
    throw std::out_of_range("Out of Range");
  }

  return ports[portId - 1];
}

// VLAN

void Switch::addVlan(uint16_t vlanId) {
  if (vlanId <= 0 || vlanId >= 4095) {
    // INVALID
    return;
  }
  activeVlans.insert(vlanId);
}

void Switch::removeVlan(uint16_t vlanId) {
  if (vlanId == 1) {
    return;
  }
  if (activeVlans.find(vlanId) != activeVlans.end()) {
    activeVlans.erase(vlanId);
    flushMacTable(vlanId);
  }
}

bool Switch::hasVlan(uint16_t vlanId) const {
  return activeVlans.find(vlanId) != activeVlans.end();
}

// MAC

void Switch::ageMacTable(uint64_t nowNs) {
  for (auto it = macTable.begin(); it != macTable.end();) {
    if (!it->second.isStatic &&
        nowNs - it->second.lastSeenNs >= macAgingTimeNs) {
      macTable.erase(it->first);
      LOG_PRINT("Delete MacEntry");
    } else {
      it++;
    }
  }
}

void Switch::flushMacTable(std::optional<uint16_t> vlanId) {
  printf("before flush MAc Table");

  if (vlanId == std::nullopt) {
    printf("flush whole mac table");
    for (auto item = macTable.begin(); item != macTable.end();) {
      if (!item->second.isStatic) {
        item = macTable.erase(item);
      } else {
        item++;
      }
    }
  } else {
    printf("flush specefic VLAN");

    for (auto item = macTable.begin(); item != macTable.end();) {
      if (item->first.first == vlanId && !item->second.isStatic) {
        item = macTable.erase(item);
      } else {
        item++;
      }
    }
  }
}

// Port Mirroring

void Switch::addMirrorSession(uint16_t monitorPort, uint16_t sourcePort,
                              MirrorDirection dir) {

  if (monitorPort <= 0 || monitorPort > ports.size() || sourcePort <= 0 ||
      sourcePort > ports.size()) {
    throw std::out_of_range("Out of Range");
  }

  if (monitorPort == sourcePort) {
    throw std::logic_error(" monitor Port is equal to source port ");
  }

  for (auto item = mirrorSessions.begin(); item != mirrorSessions.end();
       item++) {
    if (item->monitorPort == monitorPort && item->sourcePort == sourcePort) {
      item->direction = dir;
      return;
    }
  }

  mirrorSessions.push_back(MirrorSession{sourcePort, monitorPort, dir});
}

void Switch::clearMirrorSession(uint16_t monitorPort) {
  mirrorSessions.erase(std::remove_if(mirrorSessions.begin(),
                                      mirrorSessions.end(),
                                      [monitorPort](const MirrorSession &s) {
                                        return s.monitorPort == monitorPort;
                                      }),
                       mirrorSessions.end());
}

void Switch::replicateMirror(uint16_t portId, const ethFrame_t &frame,
                             MirrorDirection dir) {
  for (const auto &item : mirrorSessions) {
    if (item.sourcePort == portId &&
        (item.direction == MirrorDirection::BOTH || item.direction == dir)) {
      Port &monPort = getPort(item.monitorPort);
      if (monPort.isUp()) {
        monPort.enqueue(frame);
      }
    }
  }
}

// Control Plane

void Switch::registerControlHandler(ControlProtocol proto,
                                    ControlHandler handler) {
  controlHandlers[proto] = std::move(handler);
}

void Switch::receiveFrame(uint16_t inPortId, ethFrame_t frame, uint64_t nowNs) {
  printf("switch::receiveFrame()::%lu data = %s\n", nowNs,
         frame.payload.c_str());

  Port &inPort = getPort(inPortId);

  if (!inPort.isUp()) {
    printf("switch::receiveFrame()::%lu Port was Down and frame dropped\n",
           nowNs);
    return;
  }

  inPort.counters().rxFrames++;
  inPort.counters().rxBytes += frame.size;
  frame.ingressTime = nowNs;

  replicateMirror(inPortId, frame, MirrorDirection::RX);

  if (!inPort.checkIngressPolicer(nowNs)) {
    printf("switch::receiveFrame()::%lu, speed limited. (chechIngressPolicer) "
           "and frame dropped\n",
           nowNs);
    return;
  }

  if (frame.controlProtocol != ControlProtocol::NONE) {
    printf("switch::receiveFrame()::%lu, control frame.\n", nowNs);
    auto it = controlHandlers.find(frame.controlProtocol);
    if (it != controlHandlers.end()) {
      it->second(inPortId, frame);
    }
    return;
  }

  printf("switch::receiveFrame()::%lu, Normal Frame (ControlProtocol::NONE) \n",
         nowNs);

  if (inPort.getForwardingState() == ForwardingState::BLOCKING) {
    inPort.counters().droppedState++;

    printf("switch::receiveFrame()::%lu, ForwardingState of Port was BLOCKING. "
           "frame dropped \n",
           nowNs);
    return;
  }

  uint16_t vlan =
      frame.vlan_id.has_value() ? frame.vlan_id.value() : inPort.getPVID();

  printf("switch::receiveFrame()::%lu, vlan = %d \n", nowNs, vlan);

  if (!hasVlan(vlan) || !inPort.isVlanAllowed(vlan)) {
    inPort.counters().droppedVlan++;

    printf("switch::receiveFrame()::%lu, isVlanAllowed(%d) = %s \n", nowNs,
           vlan, inPort.isVlanAllowed(vlan) ? "true" : "false");
    return;
  }

  if ((frame.src.bytes[0] & 0x01) == 0) {
    auto key = std::make_pair(vlan, frame.src);
    auto it = macTable.find(key);
    if (it != macTable.end()) {
      printf("switch::receiveFrame()::%lu, while learning mac address, the mac "
             "address already exists in mac Table \n",
             nowNs);
      if (it->second.portId != inPortId && !it->second.isStatic) {
        printf("switch::receiveFrame()::%lu, MAC Move. (mac address already "
               "exists but port was changed\n",
               nowNs);
        it->second.portId = inPortId;
      }
      it->second.lastSeenNs = nowNs;
    } else {
      macTable[key] = MacEntry{inPortId, nowNs, false};
      printf("switch::receiveFrame()::%lu, learning mac entery from received "
             "frame\n",
             nowNs);
      printMacTable();
    }
  }

  if (inPort.getForwardingState() == ForwardingState::LEARNING) {

    printf("switch::receiveFrame()::%lu, ForwadingState is LEARNING. so we "
           "just learn the mac address and don't forward it\n",
           nowNs);
    return;
  }

  // Broadcast to all
  if (frame.isBroadcast() || (frame.dst.bytes[0] & 0x01) != 0) {
    printf("switch::receiveFrame()::%lu, frame dst was broadcast\n", nowNs);
    for (const auto &port : ports) {
      if (port.getId() != inPortId) {
        egressProcess(port.getId(), frame, vlan);
      }
    }
  } else {

    auto it = macTable.find(std::make_pair(vlan, frame.dst));
    if (it != macTable.end()) {
      printf("switch::receiveFrame()::%lu, switch know the dst port\n", nowNs);
      uint16_t targetPort = it->second.portId;
      if (targetPort == inPortId) {
        return;
      }
      egressProcess(targetPort, frame, vlan);
    } else {
      printf("switch::receiveFrame()::%lu, switch don't know where is dst "
             "port, so switch will broadcasr frame to all port \n",
             nowNs);
      for (const auto &port : ports) {
        if (port.getId() != inPortId) {
          egressProcess(port.getId(), frame, vlan);
        }
      }
    }
  }
}

// Egress Pipeline

void Switch::egressProcess(uint16_t targetPortId, ethFrame_t frame,
                           uint16_t vlan) {
  Port &outPort = getPort(targetPortId);
  if (!outPort.isUp() ||
      outPort.getForwardingState() != ForwardingState::FORWARDING) {
    return;
  }

  if (!outPort.isVlanAllowed(vlan)) {

    printf("switch::receiveFrame()::, vlan not allowed. frame dropped \n");
    return;
  }

  if (outPort.tagOnEgress(vlan)) {
    frame.vlan_id = vlan;
  } else {
    frame.vlan_id = std::nullopt;
  }

  replicateMirror(targetPortId, frame, MirrorDirection::TX);

  outPort.enqueue(frame);
}

void Switch::printMacTable() const {
  printf("\n================ [%s] MAC Address Table ================\n",
         name.c_str());
  printf("%-6s | %-19s | %-6s | %-8s | %-15s\n", "VLAN", "MAC Address", "Port",
         "Type", "Last Seen (ns)");
  printf("-----------------------------------------------------------------\n");

  if (macTable.empty()) {
    printf("  (MAC table is empty)\n");
  } else {
    for (const auto &[key, entry] : macTable) {
      printf("%-6u | %-19s | %-6u | %-8s | %lu \n", key.first,
             key.second.toString().c_str(), entry.portId,
             entry.isStatic ? "Static" : "Dynamic", entry.lastSeenNs);
    }
  }

  printf("=================================================================\n");
}