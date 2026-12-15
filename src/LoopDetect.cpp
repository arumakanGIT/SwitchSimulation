#include "LoopDetect.h"
#include "Port.h"
#include "Types.h"
#include <algorithm>
#include <cinttypes>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

std::string LoopDetectPdu::serialize() const {
  std::string buf(14, '\0');

  for (int i = 0; i < 6; ++i) {
    buf[i] = static_cast<char>(originMac.bytes[i]);
  }

  buf[6] = static_cast<char>((originPortId >> 8) & 0xFF);
  buf[7] = static_cast<char>(originPortId & 0xFF);

  buf[8] = static_cast<char>((vlanId >> 8) & 0xFF);
  buf[9] = static_cast<char>(vlanId & 0xFF);

  buf[10] = static_cast<char>((sequence >> 24) & 0xFF);
  buf[11] = static_cast<char>((sequence >> 16) & 0xFF);
  buf[12] = static_cast<char>((sequence >> 8) & 0xFF);
  buf[13] = static_cast<char>(sequence & 0xFF);

  return buf;
}

std::optional<LoopDetectPdu>
LoopDetectPdu::deserialize(const std::string &data) {
  if (data.size() < 14) {
    return std::nullopt;
  }

  auto byteAt = [&data](size_t idx) -> uint8_t {
    return static_cast<uint8_t>(data[idx]);
  };

  LoopDetectPdu pdu;

  for (size_t i = 0; i < 6; ++i) {
    pdu.originMac.bytes[i] = byteAt(i);
  }

  pdu.originPortId = (static_cast<uint16_t>(byteAt(6)) << 8) |
                     static_cast<uint16_t>(byteAt(7));

  pdu.vlanId = (static_cast<uint16_t>(byteAt(8)) << 8) |
               static_cast<uint16_t>(byteAt(9));

  pdu.sequence = (static_cast<uint32_t>(byteAt(10)) << 24) |
                 (static_cast<uint32_t>(byteAt(11)) << 16) |
                 (static_cast<uint32_t>(byteAt(12)) << 8) |
                 static_cast<uint32_t>(byteAt(13));

  return pdu;
}

LoopDetect::LoopDetect(Switch &sw) : sw(sw) {
  portsState.resize(sw.getNumPorts() + 1);

  sw.registerControlHandler(ControlProtocol::LOOP_DETECT,
                            [this](uint16_t inPortId, const ethFrame_t &frame) {
                              this->onReceiveFrame(inPortId, frame);
                            });
}

void LoopDetect::enablePort(uint16_t portId) {
  std::lock_guard<std::mutex> lock(mtx);
  if (portId == 0 || portId >= portsState.size()) {
    return;
  }
  portsState[portId].enable = true;
}

void LoopDetect::disablePort(uint16_t portId) {
  std::lock_guard<std::mutex> lock(mtx);
  if (portId == 0 || portId >= portsState.size()) {
    return;
  }
  portsState[portId].enable = false;

  if (portsState[portId].loopBlocked == true) {
    portsState[portId].loopBlocked = false;
    sw.getPort(portId).setForwardingState(ForwardingState::FORWARDING);
  }
}

void LoopDetect::enableAll() {
  std::lock_guard<std::mutex> lock(mtx);
  for (size_t i = 1; i < portsState.size(); ++i) {
    portsState[i].enable = true;
  }
}

void LoopDetect::disableAll() {
  std::lock_guard<std::mutex> lock(mtx);
  for (size_t i = 1; i < portsState.size(); ++i) {
    portsState[i].enable = false;
    if (portsState[i].loopBlocked) {
      portsState[i].loopBlocked = false;
      sw.getPort(static_cast<uint16_t>(i))
          .setForwardingState(ForwardingState::FORWARDING);
    }
  }
}

bool LoopDetect::isPortEnable(uint16_t portId) const {
  std::lock_guard<std::mutex> lock(mtx);
  if (portId == 0 || portId >= portsState.size()) {
    throw std::invalid_argument("LoopDetect::isPortEnable(): invalid portId\n");
  }
  return portsState[portId].enable;
}

void LoopDetect::setTxIntervalMs(uint64_t ms) {
  std::lock_guard<std::mutex> lock(mtx);
  txIntervalNs = ms * 1'000'000ULL;
}

void LoopDetect::setRecoveryTimeoutMs(uint64_t ms) {
  std::lock_guard<std::mutex> lock(mtx);
  recoveryTimeoutNs = ms * 1'000'000ULL;
}

void LoopDetect::tick(uint64_t nowNs) {
  std::lock_guard<std::mutex> lock(mtx);
  if (lastTxTimeNs == 0 || (nowNs - lastTxTimeNs) >= txIntervalNs) {
    lastTxTimeNs = nowNs;
    sendProbesLocked(nowNs);
  }
  checkRecoveryLocked(nowNs);
}

void LoopDetect::sendProbesLocked(uint64_t nowNs) {
  (void)nowNs;

  for (uint16_t pid = 1; pid <= sw.getNumPorts(); ++pid) {
    if (!portsState[pid].enable) {
      continue;
    }

    Port &port = sw.getPort(pid);
    if (!port.isUp()) {
      continue;
    }

    auto sendForVlan = [&](uint16_t vlan) {
      LoopDetectPdu pdu{sw.getMACAddress(), pid, vlan, seqCounter++};
      std::string serialized = pdu.serialize();

      ethFrame_t frame{};
      frame.src = sw.getMACAddress();
      frame.dst = MULTICAST;
      frame.ethertype = LOOP_DETECT_ETHERTYPE;
      frame.controlProtocol = ControlProtocol::LOOP_DETECT;
      frame.vlan_id =
          port.tagOnEgress(vlan) ? std::optional<uint16_t>(vlan) : std::nullopt;
      frame.pcp = 7;
      frame.payload = std::move(serialized);
      frame.size = std::max<uint64_t>(64, frame.payload.size() + 18);

      if (port.enqueue(std::move(frame))) {
        portsState[pid].txProbes++;
      }
    };

    if (port.getPortMode() == PortMode::ACCESS) {
      uint16_t pvid = port.getPVID();
      if (sw.hasVlan(pvid)) {
        sendForVlan(pvid);
      }
    } else {
      for (uint16_t vid : port.getVLANs()) {
        if (sw.hasVlan(vid)) {
          sendForVlan(vid);
        }
      }
    }
  }
}

void LoopDetect::checkRecoveryLocked(uint64_t nowNs) {
  for (uint16_t pid = 1; pid <= sw.getNumPorts(); pid++) {
    if (portsState[pid].loopBlocked &&
        (nowNs - portsState[pid].lastLoopDetectedNs) >= recoveryTimeoutNs) {
      portsState[pid].loopBlocked = false;
      sw.getPort(pid).setForwardingState(ForwardingState::FORWARDING);
      printf("\n[%s][LOOP-DETECT] Loop cleared on Port %u -> restored to "
             "FORWARDING\n",
             sw.getName().c_str(), pid);
    }
  }
}

void LoopDetect::onReceiveFrame(uint16_t inPortId, const ethFrame_t &frame) {
  std::lock_guard<std::mutex> lock(mtx);

  if (inPortId == 0 || inPortId >= portsState.size() ||
      portsState[inPortId].enable != true) {
    return;
  }

  std::optional<LoopDetectPdu> pdu = LoopDetectPdu::deserialize(frame.payload);
  if (!pdu.has_value()) {
    return;
  }

  uint64_t nowNs = frame.ingressTime;
  if (pdu->originMac == sw.getMACAddress()) {

    if (pdu->originPortId != inPortId && pdu->originPortId > 0 &&
        pdu->originPortId < portsState.size() &&
        portsState[pdu->originPortId].loopBlocked) {
      return;
    }
    portsState[inPortId].rxSelfLoops++;
    portsState[inPortId].lastLoopPort = pdu->originPortId;
    portsState[inPortId].lastLoopDetectedNs = nowNs;
    if (!portsState[inPortId].loopBlocked) {
      printf("!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!1\nALARAM\n!!!!!!!!!!!!!!!"
             "!!!!!!!!!!!!!!\n");
      printf(
          "LOOP DETECTED: switch = %s, port = %d (%s)\n", sw.getName().c_str(),
          inPortId,
          Port::forwardingStateStr(sw.getPort(inPortId).getForwardingState()));
      portsState[inPortId].loopBlocked = true;
      sw.getPort(inPortId).setForwardingState(ForwardingState::BLOCKING);
      sw.flushMacTable(pdu->vlanId);
    }

  } else {
    if (sw.getPort(inPortId).getForwardingState() ==
        ForwardingState::FORWARDING) {
      relayFrameLocked(inPortId, frame, pdu->vlanId);
    }
  }
}

void LoopDetect::relayFrameLocked(uint16_t inPortId, const ethFrame_t &frame,
                                  uint16_t vlan) {
  for (uint16_t outPid = 1; outPid <= sw.getNumPorts(); outPid++) {
    if (outPid == inPortId) {
      continue;
    }
    Port &outPort = sw.getPort(outPid);
    if (!outPort.isUp() ||
        outPort.getForwardingState() != ForwardingState::FORWARDING) {
      continue;
    }
    if (!outPort.isVlanAllowed(vlan)) {
      continue;
    }
    ethFrame_t outFrame = frame;
    outFrame.vlan_id = outPort.tagOnEgress(vlan) ? std::optional<uint16_t>(vlan)
                                                 : std::nullopt;
    outPort.enqueue(std::move(outFrame));
  }
}

void LoopDetect::printStatus() const {
  std::lock_guard<std::mutex> lock(mtx);

  std::printf(
      "\n================ [%s] Loop Detection Status ================\n",
      sw.getName().c_str());
  std::printf("TX Interval: %" PRIu64 " ms | Recovery Timeout: %" PRIu64
              " ms\n",
              txIntervalNs / static_cast<uint64_t>(1000000),
              recoveryTimeoutNs / static_cast<uint64_t>(1000000));
  std::printf("----------------------------------------------------------------"
              "---------\n");
  std::printf("%-4s | %-7s | %-13s | %-10s | %-10s | %-14s\n", "Port",
              "Enabled", "Status", "TX Probes", "Self Loops", "Last Loop From");
  std::printf("----------------------------------------------------------------"
              "---------\n");

  for (uint16_t pid = 1; pid <= sw.getNumPorts(); ++pid) {
    const auto &st = portsState[pid];
    const char *statusStr =
        !st.enable ? "-" : (st.loopBlocked ? "LOOP-BLOCKED" : "NORMAL");

    char lastFromStr[16];
    if (st.rxSelfLoops > 0 && st.lastLoopPort > 0) {
      std::snprintf(lastFromStr, sizeof(lastFromStr), "Port %u",
                    st.lastLoopPort);
    } else {
      std::snprintf(lastFromStr, sizeof(lastFromStr), "-");
    }

    std::printf("%-4u | %-7s | %-13s | %-10" PRIu64 " | %-10" PRIu64
                " | %-14s\n",
                pid, st.enable ? "YES" : "NO", statusStr, st.txProbes,
                st.rxSelfLoops, lastFromStr);
  }

  std::printf("================================================================"
              "=========\n\n");
}