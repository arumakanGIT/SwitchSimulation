#include "Eoam.h"
#include "Types.h"
#include <algorithm>
#include <cinttypes>
#include <cstdint>
#include <cstdio>

std::string EoamPdu::serialize() const {
  std::string buf(25, '\0');

  buf[0] = static_cast<char>(subtype);

  buf[1] = static_cast<char>((flags >> 8) & 0xFF);
  buf[2] = static_cast<char>(flags & 0xFF);

  buf[3] = static_cast<char>(code);

  for (size_t i = 0; i < 6; ++i) {
    buf[4 + i] = static_cast<char>(localMac.bytes[i]);
  }
  buf[10] = static_cast<char>(localState);
  buf[11] = static_cast<char>(loopBackMode);

  buf[12] = static_cast<char>(hasRemote ? 1 : 0);
  for (size_t i = 0; i < 6; ++i) {
    buf[13 + i] = static_cast<char>(remoteMac.bytes[i]);
  }
  buf[19] = static_cast<char>(remoteState);

  buf[20] = static_cast<char>(loopBackCmd);

  buf[21] = static_cast<char>((sequence >> 24) & 0xFF);
  buf[22] = static_cast<char>((sequence >> 16) & 0xFF);
  buf[23] = static_cast<char>((sequence >> 8) & 0xFF);
  buf[24] = static_cast<char>(sequence & 0xFF);

  return buf;
}

std::optional<EoamPdu> EoamPdu::deserialize(const std::string &data) {
  if (data.size() < 25) {
    return std::nullopt;
  }

  auto byteAt = [&data](size_t idx) -> uint8_t {
    return static_cast<uint8_t>(data[idx]);
  };

  EoamPdu pdu;
  pdu.subtype = byteAt(0);
  if (pdu.subtype != EOAM_SUBTYPE) {
    return std::nullopt;
  }

  pdu.flags = (static_cast<uint16_t>(byteAt(1)) << 8) |
              static_cast<uint16_t>(byteAt(2));

  pdu.code = static_cast<EoamCode>(byteAt(3));

  for (size_t i = 0; i < 6; ++i) {
    pdu.localMac.bytes[i] = byteAt(4 + i);
  }
  pdu.localState = byteAt(10);
  pdu.loopBackMode = byteAt(11);

  pdu.hasRemote = (byteAt(12) != 0);
  for (size_t i = 0; i < 6; ++i) {
    pdu.remoteMac.bytes[i] = byteAt(13 + i);
  }
  pdu.remoteState = byteAt(19);

  pdu.loopBackCmd = byteAt(20);

  pdu.sequence = (static_cast<uint32_t>(byteAt(21)) << 24) |
                 (static_cast<uint32_t>(byteAt(22)) << 16) |
                 (static_cast<uint32_t>(byteAt(23)) << 8) |
                 static_cast<uint32_t>(byteAt(24));

  return pdu;
}

Eoam::Eoam(Switch &sw) : sw(sw) {
  portsState.resize(sw.getNumPorts() + 1);
  sw.registerControlHandler(ControlProtocol::EOAM,
                            [this](uint16_t inPortId, const ethFrame_t &frame) {
                              this->onReceiveFrame(inPortId, frame);
                            });
  sw.registerLoopbackCheckHandler([this](uint16_t portId) -> bool {
    return this->isRemoteLoopbackActive(portId);
  });
}

void Eoam::enablePort(uint16_t portId) {
  std::lock_guard<std::mutex> lock(mtx);
  if (portId == 0 || portId >= portsState.size()) {
    return;
  }

  portsState[portId].enabled = true;
  if (sw.getPort(portId).isUp()) {
    portsState[portId].state = EoamState::ACTIVE_SEND_LOCAL;
  } else {
    portsState[portId].state = EoamState::FAULT;
  }
}

void Eoam::disablePort(uint16_t portId) {
  std::lock_guard<std::mutex> lock(mtx);
  if (portId == 0 || portId >= portsState.size()) {
    return;
  }

  portsState[portId].enabled = false;
  portsState[portId].hasPeer = false;
  portsState[portId].remoteLoopbackEnabled = false;
  portsState[portId].state = EoamState::DISABLED;

  portsState[portId].peerInLoopback = false;
  portsState[portId].peerFlags = 0;
}

void Eoam::enableAll() {
  std::lock_guard<std::mutex> lock(mtx);
  for (uint16_t portId = 1; portId <= sw.getNumPorts(); portId++) {
    portsState[portId].enabled = true;
    if (sw.getPort(portId).isUp()) {
      portsState[portId].state = EoamState::ACTIVE_SEND_LOCAL;
    } else {
      portsState[portId].state = EoamState::FAULT;
    }
  }
}

void Eoam::disableAll() {
  std::lock_guard<std::mutex> lock(mtx);
  for (uint16_t portId = 1; portId <= sw.getNumPorts(); portId++) {
    portsState[portId].enabled = false;
    portsState[portId].hasPeer = false;
    portsState[portId].remoteLoopbackEnabled = false;
    portsState[portId].state = EoamState::DISABLED;

    portsState[portId].peerInLoopback = false;
    portsState[portId].peerFlags = 0;
  }
}

void Eoam::setLinkFault(uint16_t portId, bool fault) {
  std::lock_guard<std::mutex> lock(mtx);
  if (portId == 0 || portId >= portsState.size()) {
    return;
  }

  uint16_t mask = eoamFlagMask(EoamFlags::LINK_FAULT);
  if (fault) {
    portsState[portId].localFlags |= mask;
  } else {
    portsState[portId].localFlags &= ~mask;
  }

  if (portsState[portId].enabled && sw.getPort(portId).isUp()) {
    sendInfoPduLocked(portId);
  }
}

void Eoam::sendDyingGasp(uint16_t portId) {
  std::lock_guard<std::mutex> lock(mtx);
  if (portId == 0 || portId >= portsState.size()) {
    return;
  }

  if (portsState[portId].enabled && sw.getPort(portId).isUp()) {
    sendInfoPduLocked(portId, eoamFlagMask(EoamFlags::DYING_GASP));
  }
}

void Eoam::setRemoteLoopback(uint16_t portId, bool enable) {
  std::lock_guard<std::mutex> lock(mtx);
  if (portId == 0 || portId >= portsState.size()) {
    return;
  }

  Port &port = sw.getPort(portId);
  if (!portsState[portId].enabled || !port.isUp()) {
    return;
  }

  EoamPdu pdu{};
  pdu.subtype = EOAM_SUBTYPE;
  pdu.flags = portsState[portId].localFlags;
  pdu.code = EoamCode::LOOPBACK_CONTROL;
  pdu.localMac = sw.getMACAddress();
  pdu.localState = static_cast<uint8_t>(portsState[portId].state);
  pdu.loopBackMode = portsState[portId].remoteLoopbackEnabled ? 1 : 0;
  pdu.hasRemote = portsState[portId].hasPeer;
  pdu.remoteMac = portsState[portId].peerMac;
  pdu.loopBackCmd = enable ? 0x01 : 0x02;
  pdu.sequence = seqCounter++;

  std::string payload = pdu.serialize();
  ethFrame_t frame{};
  frame.src = sw.getMACAddress();
  frame.dst = EOAM_MULTICAST;
  frame.ethertype = EOAM_ETHERTYPE;
  frame.controlProtocol = ControlProtocol::EOAM;
  frame.vlan_id = std::nullopt;

  frame.pcp = 7;
  frame.payload = std::move(payload);
  frame.size = std::max<uint64_t>(64, frame.payload.size() + 18);

  if (port.enqueue(std::move(frame))) {
    portsState[portId].txCount++;
    portsState[portId].peerInLoopback = enable;
  }
}

namespace {

const char *eoamStateStr(EoamState s) {
  switch (s) {
  case EoamState::DISABLED:
    return "DISABLED";
  case EoamState::FAULT:
    return "FAULT";
  case EoamState::ACTIVE_SEND_LOCAL:
    return "ACTIVE_SEND_LOCAL";
  case EoamState::SEND_LOCAL_REMOTE:
    return "SEND_LOCAL_REMOTE";
  case EoamState::SEND_LOCAL_REMOTE_OK:
    return "OPERATIONAL (OK)";
  }
  return "UNKNOWN";
}

std::string eoamFlagsStr(uint16_t flags) {
  if (flags == 0) {
    return "NONE";
  }
  std::string out;
  if (flags & eoamFlagMask(EoamFlags::LINK_FAULT)) {
    out += "LINK_FAULT ";
  }
  if (flags & eoamFlagMask(EoamFlags::DYING_GASP)) {
    out += "DYING_GASP ";
  }
  if (flags & eoamFlagMask(EoamFlags::CRITICAL_EVENT)) {
    out += "CRITICAL_EVENT ";
  }
  if (!out.empty() && out.back() == ' ') {
    out.pop_back();
  }
  return out;
}

} // namespace

void Eoam::onReceiveFrame(uint16_t inPortId, const ethFrame_t &frame) {
  std::lock_guard<std::mutex> lock(mtx);

  if (inPortId == 0 || inPortId >= portsState.size() ||
      !portsState[inPortId].enabled) {
    return;
  }

  std::optional<EoamPdu> pdu = EoamPdu::deserialize(frame.payload);
  if (!pdu.has_value()) {
    return;
  }

  EoamPortState &st = portsState[inPortId];
  st.rxCount++;
  st.lastRxTimeNs = frame.ingressTime;
  st.hasPeer = true;
  st.peerMac = pdu->localMac;
  st.peerFlags = pdu->flags;

  if (pdu->flags & eoamFlagMask(EoamFlags::DYING_GASP)) {
    std::printf(
        "\n[!] [%s][EOAM ALARM] Port %u received DYING_GASP from peer %s\n",
        sw.getName().c_str(), inPortId, pdu->localMac.toString().c_str());
  }
  if (pdu->flags & eoamFlagMask(EoamFlags::LINK_FAULT)) {
    std::printf("\n[!] [%s][EOAM ALARM] Port %u received LINK_FAULT "
                "(unidirectional fault) from peer %s\n",
                sw.getName().c_str(), inPortId,
                pdu->localMac.toString().c_str());
  }
  if (pdu->flags & eoamFlagMask(EoamFlags::CRITICAL_EVENT)) {
    std::printf(
        "\n[!] [%s][EOAM ALARM] Port %u received CRITICAL_EVENT from peer %s\n",
        sw.getName().c_str(), inPortId, pdu->localMac.toString().c_str());
  }

  EoamState prevState = st.state;
  if (!pdu->hasRemote || !(pdu->remoteMac == sw.getMACAddress())) {
    st.state = EoamState::SEND_LOCAL_REMOTE;
  } else {
    st.state = EoamState::SEND_LOCAL_REMOTE_OK;
    if (prevState != EoamState::SEND_LOCAL_REMOTE_OK) {
      std::printf(
          "\n[+] [%s][EOAM] Port %u session UP with peer %s (OPERATIONAL)\n",
          sw.getName().c_str(), inPortId, st.peerMac.toString().c_str());
    }
  }

  if (pdu->code == EoamCode::LOOPBACK_CONTROL) {
    if (pdu->loopBackCmd == 0x01) {
      if (!st.remoteLoopbackEnabled) {
        st.remoteLoopbackEnabled = true;
        std::printf("\n[*] [%s][EOAM] Port %u entered REMOTE LOOPBACK mode "
                    "(requested by %s)\n",
                    sw.getName().c_str(), inPortId,
                    st.peerMac.toString().c_str());
      }
    } else if (pdu->loopBackCmd == 0x02) {
      if (st.remoteLoopbackEnabled) {
        st.remoteLoopbackEnabled = false;
        std::printf("\n[*] [%s][EOAM] Port %u exited REMOTE LOOPBACK mode\n",
                    sw.getName().c_str(), inPortId);
      }
    }
  }
}

void Eoam::tick(uint64_t nowNs) {
  std::lock_guard<std::mutex> lock(mtx);

  if (lastTxTimeNs == 0 || (nowNs - lastTxTimeNs) >= txIntervalNs) {
    lastTxTimeNs = nowNs;

    for (uint16_t pid = 1; pid <= sw.getNumPorts(); ++pid) {
      if (!portsState[pid].enabled) {
        continue;
      }

      Port &port = sw.getPort(pid);
      if (!port.isUp()) {
        portsState[pid].state = EoamState::FAULT;
        portsState[pid].hasPeer = false;
        portsState[pid].remoteLoopbackEnabled = false;
        continue;
      }

      if (portsState[pid].state == EoamState::FAULT ||
          portsState[pid].state == EoamState::DISABLED) {
        portsState[pid].state = EoamState::ACTIVE_SEND_LOCAL;
      }

      sendInfoPduLocked(pid, 0);
    }
  }

  checkTimeoutsLocked(nowNs);
}

void Eoam::sendInfoPduLocked(uint16_t portId, uint16_t extraFlags) {
  if (portId == 0 || portId >= portsState.size()) {
    return;
  }

  Port &port = sw.getPort(portId);
  if (!port.isUp()) {
    return;
  }

  EoamPortState &st = portsState[portId];

  EoamPdu pdu{};
  pdu.subtype = EOAM_SUBTYPE;
  pdu.flags = st.localFlags | extraFlags;
  pdu.code = EoamCode::INFO;

  pdu.localMac = sw.getMACAddress();
  pdu.localState = static_cast<uint8_t>(st.state);
  pdu.loopBackMode = st.remoteLoopbackEnabled ? 1 : 0;

  pdu.hasRemote = st.hasPeer;
  if (st.hasPeer) {
    pdu.remoteMac = st.peerMac;
    pdu.remoteState = static_cast<uint8_t>(st.state);
  }

  pdu.loopBackCmd = 0;
  pdu.sequence = seqCounter++;

  std::string payload = pdu.serialize();

  ethFrame_t frame{};
  frame.src = sw.getMACAddress();
  frame.dst = EOAM_MULTICAST;
  frame.ethertype = EOAM_ETHERTYPE;
  frame.controlProtocol = ControlProtocol::EOAM;
  frame.vlan_id = std::nullopt;

  frame.pcp = 7;
  frame.payload = std::move(payload);
  frame.size = std::max<uint64_t>(64, frame.payload.size() + 18);

  if (port.enqueue(std::move(frame))) {
    st.txCount++;
  }
}

void Eoam::checkTimeoutsLocked(uint64_t nowNs) {
  for (uint16_t pid = 1; pid <= sw.getNumPorts(); ++pid) {
    EoamPortState &st = portsState[pid];
    if (!st.enabled || !st.hasPeer) {
      continue;
    }

    if (nowNs > st.lastRxTimeNs &&
        (nowNs - st.lastRxTimeNs) >= linkLostTimeoutNs) {
      std::printf("\n[!] [%s][EOAM TIMEOUT] Port %u lost OAM heartbeat from "
                  "peer %s (5s timeout)\n",
                  sw.getName().c_str(), pid, st.peerMac.toString().c_str());
      st.hasPeer = false;
      st.peerMac = MACAddress{};
      st.peerFlags = 0;
      st.remoteLoopbackEnabled = false;
      st.peerInLoopback = false;
      st.state = sw.getPort(pid).isUp() ? EoamState::ACTIVE_SEND_LOCAL
                                        : EoamState::FAULT;
    }
  }
}

void Eoam::printStatus() const {
  std::lock_guard<std::mutex> lock(mtx);

  std::printf("\n=========================== [%s] IEEE 802.3ah EOAM Status "
              "===========================\n",
              sw.getName().c_str());
  std::printf("%-4s | %-4s | %-18s | %-17s | %-15s | %-8s | %-6s | %-6s\n",
              "Port", "En", "Discovery State", "Peer MAC", "Peer Flags",
              "Loopback", "TX", "RX");
  std::printf("----------------------------------------------------------------"
              "---------------------\n");

  for (uint16_t pid = 1; pid <= sw.getNumPorts(); ++pid) {
    const EoamPortState &st = portsState[pid];
    std::string peerMacStr = st.hasPeer ? st.peerMac.toString() : "-";
    std::string flagsStr = st.hasPeer ? eoamFlagsStr(st.peerFlags) : "-";
    const char *lbStr = st.remoteLoopbackEnabled
                            ? "LOCAL-LB"
                            : (st.peerInLoopback ? "PEER-LB" : "OFF");

    std::printf("%-4u | %-4s | %-18s | %-17s | %-15s | %-8s | %-6" PRIu64
                " | %-6" PRIu64 "\n",
                pid, st.enabled ? "YES" : "NO", eoamStateStr(st.state),
                peerMacStr.c_str(), flagsStr.c_str(), lbStr, st.txCount,
                st.rxCount);
  }

  std::printf("================================================================"
              "=====================\n\n");
}

bool Eoam::isRemoteLoopbackActive(uint16_t portId) const {
  std::lock_guard<std::mutex> lock(mtx);
  if (portId == 0 || portId >= portsState.size()) {
    return false;
  }
  return portsState[portId].enabled && portsState[portId].remoteLoopbackEnabled;
}