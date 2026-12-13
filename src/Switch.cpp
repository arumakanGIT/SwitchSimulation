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
  for (auto item : mirrorSessions) {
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
  // TODO:
  // تابع پردازشگر پروتکل (مثل RSTP یا LACP) را در نقشه controlHandlers[proto]
  // ذخیره کن.
}

void Switch::receiveFrame(uint16_t inPortId, ethFrame_t frame, uint64_t nowNs) {

  Port &inPort = getPort(inPortId);
  if (!inPort.isUp()) {
    return;
  }

  inPort.counters().rxFrames++;
  inPort.counters().rxBytes += frame.size;

  frame.ingressTime = nowNs;

  replicateMirror(inPortId, frame, MirrorDirection::RX);

  if (!inPort.checkIngressPolicer(nowNs)) {
    return;
  }

  if (frame.controlProtocol != ControlProtocol::NONE) {
    auto it = controlHandlers.find(frame.controlProtocol);
    if (it != controlHandlers.end()) {
      it->second(inPortId, frame);
    }
    return;
  }
  // CPU (Control Plane Punt)
  // - نکته واقعی: بسته‌های کنترلی (BPDU, LACP, ERPS,
  // OAM, PTP) حتی روی پورت BLOCKING هم دریافت می‌شوند
  //   و هرگز به پورت‌های دیگر Flood نمی‌شوند!
  // - اگر frame.controlProto != ControlProtocol::NONE بود:
  //   - در controlHandlers دنبال frame.controlProto بگرد.
  //   - اگر پیدا شد، هندلرش را صدا بزن: it->second(inPortId, frame);
  //   - در هر صورت return کن.

  // RSTP or ERPS
  if (inPort.getForwardingState() == ForwardingState::BLOCKING) {
    inPort.counters().droppedState++;
    return;
  }

  uint16_t vlan =
      frame.vlan_id.has_value() ? frame.vlan_id.value() : inPort.getPVID();

  if (!hasVlan(vlan) || !inPort.isVlanAllowed(vlan)) {
    inPort.counters().droppedVlan++;
    return;
  }

  if ((frame.src.bytes[0] & 0x01) == 0) {
    auto key = std::make_pair(vlan, frame.src);
    if (macTable.find(key) != macTable.end()) {
      if (macTable[key].portId != inPortId && !macTable[key].isStatic) {
        LOG_PRINT("MAC Move");
        macTable[key].portId = inPortId;
      }
    } else {
      macTable[key] = MacEntry{inPortId, nowNs, false};
    }
  }

  if (inPort.getForwardingState() == ForwardingState::LEARNING) {
    return;
  }

  if ((frame.dst.bytes[0] & 0x01) != 0) {
    for (auto port : ports) {
      if (port.getId() != inPortId) {
        egressProcess(port.getId(), frame, vlan);
      }
    }
  }

  // - اگر frame.isBroadcast() است یا بیت Multicast دارد ((frame.dst.bytes[0] &
  // 0x01) != 0):
  //   - Flooding: روی تمام پورت‌های 1 تا getNumPorts()
  //   حلقه بزن؛ هر پورتی که
  //   != inPortId بود، egressProcess را صدا بزن.
  // - در غیر این صورت (Unicast):
  else {
    if (macTable.find(std::make_pair(vlan, frame.dst)) != macTable.end()) {
      egressProcess(macTable[std::make_pair(vlan, frame.dst)].portId, frame,
                    vlan);
    } else {
      for (auto port : ports) {
        if (port.getId() != inPortId) {
          egressProcess(port.getId(), frame, vlan);
        }
      }
    }
  }
  //   - در macTable به دنبال {vlan, frame.dst} بگرد.
  //   - اگر پیدا نشد (Unknown Unicast):
  //     - Flooding: روی تمام پورت‌ها به جز inPortId تابع
  //     egressProcess را صدا بزن.
  //   - اگر پیدا شد (Known Unicast):
  //     - uint16_t targetPort = it->second.portId;
  //     - اگر targetPort == inPortId بود -> Drop کن (بسته به پورتی که از آن
  //     آمده برنمی‌گردد) و return.
  //     - در غیر این صورت -> egressProcess(targetPort, frame, vlan) را صدا بزن.
}

// Egress Pipeline

void Switch::egressProcess(uint16_t targetPortId, ethFrame_t frame,
                           uint16_t vlan) {
  // TODO: هر بسته‌ای که قصد خروج از یک پورت را
  // دارد باید از این فیلترهای خروجی رد شود:

  // 1. پورت مقصد را بگیر: Port &outPort = getPort(targetPortId);
  // 2. اگر !outPort.isUp() یا outPort.getForwardingState() !=
  // ForwardingState::FORWARDING بود -> return.
  // 3. بررسی عضویت VLAN در خروجی (Egress VLAN Filtering):
  //    - اگر !outPort.isVlanAllowed(vlan) بود -> return (بسته اجازه خروج روی
  //    این پورت را ندارد).
  // 4. اعمال قوانین تگ‌گذاری 802.1Q (Tag / Untag):
  //    - اگر outPort.tagOnEgress(vlan) == true بود -> frame.vlan_id = vlan;
  //    - در غیر این صورت -> frame.vlan_id = std::nullopt; (تگ حذف
  //    می‌شود تا فریم Untagged خارج شود).
  // 5. آینه‌سازی خروجی (Egress SPAN - بعد از اعمال
  // تغییرات تگ VLAN روی فریم!):
  //    - صدا بزن: replicateMirror(targetPortId, frame, MirrorDirection::TX);
  // 6. تحویل به صف سخت‌افزاری QoS پورت خروجی:
  //    - outPort.enqueue(std::move(frame));
}