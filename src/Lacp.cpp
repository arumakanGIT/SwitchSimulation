#include "Lacp.h"
#include <algorithm>
#include <cinttypes>
#include <cstdio>

namespace {

void writeU16(std::string &buf, size_t offset, uint16_t val) {
  buf[offset] = static_cast<char>((val >> 8) & 0xFF);
  buf[offset + 1] = static_cast<char>(val & 0xFF);
}

uint16_t readU16(const std::string &buf, size_t offset) {
  return (static_cast<uint16_t>(static_cast<uint8_t>(buf[offset])) << 8) |
         static_cast<uint16_t>(static_cast<uint8_t>(buf[offset + 1]));
}

void writePortInfo(std::string &buf, size_t offset, const LacpPortInfo &info) {
  writeU16(buf, offset, info.systemPriority);
  for (size_t i = 0; i < 6; ++i) {
    buf[offset + 2 + i] = static_cast<char>(info.systemMac.bytes[i]);
  }
  writeU16(buf, offset + 8, info.key);
  writeU16(buf, offset + 10, info.portPriority);
  writeU16(buf, offset + 12, info.portNumber);
  buf[offset + 14] = static_cast<char>(info.state);
}

LacpPortInfo readPortInfo(const std::string &buf, size_t offset) {
  LacpPortInfo info;
  info.systemPriority = readU16(buf, offset);
  for (size_t i = 0; i < 6; ++i) {
    info.systemMac.bytes[i] = static_cast<uint8_t>(buf[offset + 2 + i]);
  }
  info.key = readU16(buf, offset + 8);
  info.portPriority = readU16(buf, offset + 10);
  info.portNumber = readU16(buf, offset + 12);
  info.state = static_cast<uint8_t>(buf[offset + 14]);
  return info;
}

std::string lacpStateStr(uint8_t state) {
  std::string out;
  if (state & lacpFlagMask(LacpFlag::ACTIVITY))
    out += "ACT ";
  if (state & lacpFlagMask(LacpFlag::TIMEOUT))
    out += "SHORT ";
  if (state & lacpFlagMask(LacpFlag::AGGREGATION))
    out += "AGG ";
  if (state & lacpFlagMask(LacpFlag::SYNC))
    out += "SYNC ";
  if (state & lacpFlagMask(LacpFlag::COLLECTING))
    out += "COL ";
  if (state & lacpFlagMask(LacpFlag::DISTRIBUTING))
    out += "DIST ";

  if (out.empty()) {
    return "NONE";
  }
  out.pop_back();
  return out;
}

} // namespace

std::string LacpPdu::serialize() const {
  std::string buf(32, '\0');
  buf[0] = static_cast<char>(subtype);
  buf[1] = static_cast<char>(version);

  writePortInfo(buf, 2, actor);
  writePortInfo(buf, 17, partner);

  return buf;
}

std::optional<LacpPdu> LacpPdu::deserialize(const std::string &data) {
  if (data.size() < 32) {
    return std::nullopt;
  }

  uint8_t sub = static_cast<uint8_t>(data[0]);
  if (sub != LACP_SUBTYPE) {
    return std::nullopt;
  }

  LacpPdu pdu;
  pdu.subtype = sub;
  pdu.version = static_cast<uint8_t>(data[1]);
  pdu.actor = readPortInfo(data, 2);
  pdu.partner = readPortInfo(data, 17);

  return pdu;
}

LacpEngine::LacpEngine(Switch &sw) : sw(sw) {
  portsState.resize(sw.getNumPorts() + 1);

  sw.registerControlHandler(ControlProtocol::LACP,
                            [this](uint16_t inPortId, const ethFrame_t &frame) {
                              this->onReceiveFrame(inPortId, frame);
                            });

  sw.registerLagHandlers(
      [this](uint16_t portId) -> std::optional<uint16_t> {
        return this->getActiveLagForPort(portId);
      },
      [this](uint16_t lagId) -> std::vector<uint16_t> {
        return this->getDistributingPorts(lagId);
      });
}

void LacpEngine::addPortToLag(uint16_t portId, uint16_t lagId, bool active,
                              uint16_t priority) {
  std::lock_guard<std::mutex> lock(mtx);
  if (portId == 0 || portId >= portsState.size() || lagId == 0) {
    return;
  }

  LacpPortState &st = portsState[portId];
  st.enabled = true;
  st.lagId = lagId;
  st.activeMode = active;
  st.portPriority = priority;
  st.isStandby = false;
  st.hasPartner = false;
  st.partner = LacpPortInfo{};
  st.lastRxTimeNs = 0;

  st.actorState =
      lacpFlagMask(LacpFlag::TIMEOUT) | lacpFlagMask(LacpFlag::AGGREGATION);
  if (active) {
    st.actorState |= lacpFlagMask(LacpFlag::ACTIVITY);
  }

  sw.getPort(portId).setLagId(lagId);

  printf("lacp::addPortToLag()::%lu [%s] portId = %u added to LAG = %u "
         "(mode = %s, priority = %u)\n",
         lastTxTimeNs, sw.getName().c_str(), portId, lagId,
         active ? "ACTIVE" : "PASSIVE", priority);

  evaluateLagGroupLocked(lagId, lastTxTimeNs);

  if (sw.getPort(portId).isUp() && active) {
    sendLacpPduLocked(portId, lastTxTimeNs);
  }
}

void LacpEngine::removePortFromLag(uint16_t portId) {
  std::lock_guard<std::mutex> lock(mtx);
  if (portId == 0 || portId >= portsState.size()) {
    return;
  }

  LacpPortState &st = portsState[portId];
  uint16_t oldLagId = st.lagId;

  st.enabled = false;
  st.lagId = 0;
  st.isStandby = false;
  st.actorState = 0;
  st.hasPartner = false;
  st.partner = LacpPortInfo{};
  st.lastRxTimeNs = 0;

  sw.getPort(portId).setLagId(std::nullopt);

  if (oldLagId != 0) {
    printf("lacp::removePortFromLag()::%lu [%s] portId = %u removed from LAG = "
           "%u\n",
           lastTxTimeNs, sw.getName().c_str(), portId, oldLagId);
    evaluateLagGroupLocked(oldLagId, lastTxTimeNs);
    sw.flushMacTable();
  }
}

void LacpEngine::setLagMaxActive(uint16_t lagId, uint16_t maxActive) {
  std::lock_guard<std::mutex> lock(mtx);
  if (lagId == 0) {
    return;
  }

  lagMaxActiveMap[lagId] = maxActive;
  printf("lacp::setLagMaxActive()::%lu [%s] LAG = %u maxActive = %u\n",
         lastTxTimeNs, sw.getName().c_str(), lagId, maxActive);

  evaluateLagGroupLocked(lagId, lastTxTimeNs);
}

void LacpEngine::setPortPriority(uint16_t portId, uint16_t priority) {
  std::lock_guard<std::mutex> lock(mtx);
  if (portId == 0 || portId >= portsState.size() ||
      !portsState[portId].enabled) {
    return;
  }

  portsState[portId].portPriority = priority;
  printf("lacp::setPortPriority()::%lu [%s] portId = %u priority = %u\n",
         lastTxTimeNs, sw.getName().c_str(), portId, priority);

  evaluateLagGroupLocked(portsState[portId].lagId, lastTxTimeNs);
}

std::optional<uint16_t> LacpEngine::getActiveLagForPort(uint16_t portId) const {
  std::lock_guard<std::mutex> lock(mtx);
  if (portId == 0 || portId >= portsState.size()) {
    return std::nullopt;
  }

  const LacpPortState &st = portsState[portId];
  if (!st.enabled || st.lagId == 0 || st.isStandby ||
      !sw.getPort(portId).isUp()) {
    return std::nullopt;
  }

  uint8_t readyMask =
      lacpFlagMask(LacpFlag::COLLECTING) | lacpFlagMask(LacpFlag::DISTRIBUTING);
  if ((st.actorState & readyMask) == readyMask) {
    return st.lagId;
  }

  return std::nullopt;
}

std::vector<uint16_t> LacpEngine::getDistributingPorts(uint16_t lagId) const {
  std::lock_guard<std::mutex> lock(mtx);
  std::vector<uint16_t> result;
  if (lagId == 0) {
    return result;
  }

  uint8_t readyMask =
      lacpFlagMask(LacpFlag::COLLECTING) | lacpFlagMask(LacpFlag::DISTRIBUTING);

  for (uint16_t pid = 1; pid < portsState.size(); ++pid) {
    const LacpPortState &st = portsState[pid];
    if (st.enabled && st.lagId == lagId && !st.isStandby &&
        sw.getPort(pid).isUp() && (st.actorState & readyMask) == readyMask) {
      result.push_back(pid);
    }
  }

  return result;
}

void LacpEngine::evaluateLagGroupLocked(uint16_t lagId, uint64_t nowNs) {
  if (lagId == 0) {
    return;
  }

  std::vector<uint16_t> eligiblePorts;
  std::optional<MACAddress> groupPartnerMac;
  uint16_t groupPartnerSysPrio = 0;
  uint16_t groupPartnerKey = 0;

  std::vector<uint16_t> groupMembers;
  for (uint16_t pid = 1; pid < portsState.size(); ++pid) {
    if (portsState[pid].enabled && portsState[pid].lagId == lagId) {
      groupMembers.push_back(pid);
    }
  }

  std::sort(groupMembers.begin(), groupMembers.end(),
            [this](uint16_t a, uint16_t b) {
              if (portsState[a].portPriority != portsState[b].portPriority) {
                return portsState[a].portPriority < portsState[b].portPriority;
              }
              return a < b;
            });

  for (uint16_t pid : groupMembers) {
    LacpPortState &st = portsState[pid];
    Port &port = sw.getPort(pid);

    if (!port.isUp() || !st.hasPartner) {
      continue;
    }

    bool partnerAgg =
        (st.partner.state & lacpFlagMask(LacpFlag::AGGREGATION)) != 0;
    if (!partnerAgg || st.partner.key == 0) {
      printf("lacp::evaluateLagGroupLocked()::%lu [%s] portId = %u negotiation "
             "failed with partner = %s (not aggregatable or key = 0)\n",
             nowNs, sw.getName().c_str(), pid,
             st.partner.systemMac.toString().c_str());
      continue;
    }

    if (!groupPartnerMac.has_value()) {
      groupPartnerMac = st.partner.systemMac;
      groupPartnerSysPrio = st.partner.systemPriority;
      groupPartnerKey = st.partner.key;
      eligiblePorts.push_back(pid);
    } else if (*groupPartnerMac == st.partner.systemMac &&
               groupPartnerSysPrio == st.partner.systemPriority &&
               groupPartnerKey == st.partner.key) {
      eligiblePorts.push_back(pid);
    } else {
      printf("lacp::evaluateLagGroupLocked()::%lu [%s] portId = %u partner "
             "mismatch: got %s (key = %u), expected %s (key = %u)\n",
             nowNs, sw.getName().c_str(), pid,
             st.partner.systemMac.toString().c_str(), st.partner.key,
             groupPartnerMac->toString().c_str(), groupPartnerKey);
    }
  }

  uint16_t maxActive = 0;
  auto maxIt = lagMaxActiveMap.find(lagId);
  if (maxIt != lagMaxActiveMap.end()) {
    maxActive = maxIt->second;
  }

  bool topologyChanged = false;
  uint8_t readyMask =
      lacpFlagMask(LacpFlag::COLLECTING) | lacpFlagMask(LacpFlag::DISTRIBUTING);

  for (uint16_t pid : groupMembers) {
    LacpPortState &st = portsState[pid];
    uint8_t prevState = st.actorState;
    bool prevStandby = st.isStandby;

    uint8_t baseFlags =
        lacpFlagMask(LacpFlag::TIMEOUT) | lacpFlagMask(LacpFlag::AGGREGATION);
    if (st.activeMode) {
      baseFlags |= lacpFlagMask(LacpFlag::ACTIVITY);
    }

    auto eligIt = std::find(eligiblePorts.begin(), eligiblePorts.end(), pid);
    if (eligIt == eligiblePorts.end()) {
      st.isStandby = false;
      st.actorState = baseFlags;
    } else {
      size_t rank =
          static_cast<size_t>(std::distance(eligiblePorts.begin(), eligIt));

      if (maxActive > 0 && rank >= maxActive) {
        st.isStandby = true;
        st.actorState = baseFlags;
      } else {
        st.isStandby = false;
        uint8_t nextState = baseFlags | lacpFlagMask(LacpFlag::SYNC);

        if (st.partner.state & lacpFlagMask(LacpFlag::SYNC)) {
          nextState |= lacpFlagMask(LacpFlag::COLLECTING) |
                       lacpFlagMask(LacpFlag::DISTRIBUTING);
        }
        st.actorState = nextState;
      }
    }

    if (!prevStandby && st.isStandby) {
      printf("lacp::evaluateLagGroupLocked()::%lu [%s] portId = %u (prio = %u) "
             "entered BACKUP/STANDBY in LAG = %u (maxActive = %u)\n",
             nowNs, sw.getName().c_str(), pid, st.portPriority, lagId,
             maxActive);
    } else if (prevStandby && !st.isStandby &&
               (st.actorState & lacpFlagMask(LacpFlag::SYNC))) {
      printf("lacp::evaluateLagGroupLocked()::%lu [%s] FAILOVER: backup "
             "portId = %u (prio = %u) promoted to ACTIVE in LAG = %u\n",
             nowNs, sw.getName().c_str(), pid, st.portPriority, lagId);
    }

    if (st.actorState != prevState) {
      printf("lacp::evaluateLagGroupLocked()::%lu [%s] portId = %u state "
             "changed: [%s] -> [%s]\n",
             nowNs, sw.getName().c_str(), pid, lacpStateStr(prevState).c_str(),
             lacpStateStr(st.actorState).c_str());

      bool wasReady = (prevState & readyMask) == readyMask;
      bool isReady = (st.actorState & readyMask) == readyMask;

      if (!wasReady && isReady) {
        printf("lacp::evaluateLagGroupLocked()::%lu [%s] portId = %u "
               "ESTABLISHED (COLLECTING | DISTRIBUTING) in LAG = %u with "
               "partner = %s (partnerPort = %u)\n",
               nowNs, sw.getName().c_str(), pid, lagId,
               st.partner.systemMac.toString().c_str(), st.partner.portNumber);
        topologyChanged = true;
      } else if (wasReady && !isReady) {
        printf("lacp::evaluateLagGroupLocked()::%lu [%s] portId = %u "
               "DISCONNECTED from active LAG = %u\n",
               nowNs, sw.getName().c_str(), pid, lagId);
        topologyChanged = true;
      }

      sendLacpPduLocked(pid, nowNs);
    }
  }

  if (topologyChanged) {
    sw.flushMacTable();
  }
}

void LacpEngine::onReceiveFrame(uint16_t inPortId, const ethFrame_t &frame) {
  std::lock_guard<std::mutex> lock(mtx);

  if (inPortId == 0 || inPortId >= portsState.size() ||
      !portsState[inPortId].enabled) {
    return;
  }

  std::optional<LacpPdu> pdu = LacpPdu::deserialize(frame.payload);
  if (!pdu.has_value()) {
    return;
  }

  LacpPortState &st = portsState[inPortId];
  bool firstDiscovery = !st.hasPartner;

  st.rxCount++;
  st.lastRxTimeNs = frame.ingressTime;
  st.hasPartner = true;
  st.partner = pdu->actor;

  printf("lacp::onReceiveFrame()::%lu [%s] RX LACPDU on portId = %u from "
         "partner = %s (partnerPort = %u, key = %u, flags = [%s])\n",
         frame.ingressTime, sw.getName().c_str(), inPortId,
         pdu->actor.systemMac.toString().c_str(), pdu->actor.portNumber,
         pdu->actor.key, lacpStateStr(pdu->actor.state).c_str());

  if (firstDiscovery) {
    printf("lacp::onReceiveFrame()::%lu [%s] portId = %u discovered new "
           "partner = %s (partnerPort = %u, key = %u)\n",
           frame.ingressTime, sw.getName().c_str(), inPortId,
           pdu->actor.systemMac.toString().c_str(), pdu->actor.portNumber,
           pdu->actor.key);
  }

  evaluateLagGroupLocked(st.lagId, frame.ingressTime);
}

void LacpEngine::sendLacpPduLocked(uint16_t portId, uint64_t nowNs) {
  if (portId == 0 || portId >= portsState.size()) {
    return;
  }

  Port &port = sw.getPort(portId);
  LacpPortState &st = portsState[portId];

  if (!st.enabled || !port.isUp()) {
    return;
  }

  LacpPdu pdu{};
  pdu.subtype = LACP_SUBTYPE;
  pdu.version = LACP_VERSION;

  pdu.actor.systemPriority = systemPriority;
  pdu.actor.systemMac = sw.getMACAddress();
  pdu.actor.key = st.lagId;
  pdu.actor.portPriority = st.portPriority;
  pdu.actor.portNumber = portId;
  pdu.actor.state = st.actorState;

  if (st.hasPartner) {
    pdu.partner = st.partner;
  }

  ethFrame_t frame{};
  frame.src = sw.getMACAddress();
  frame.dst = LACP_MULTICAST;
  frame.ethertype = LACP_ETHERTYPE;
  frame.controlProtocol = ControlProtocol::LACP;
  frame.vlan_id = std::nullopt;
  frame.pcp = 7;
  frame.payload = pdu.serialize();
  frame.size = std::max<uint64_t>(64, frame.payload.size() + 18);

  if (port.enqueue(std::move(frame))) {
    st.txCount++;
    printf("lacp::sendLacpPduLocked()::%lu [%s] TX LACPDU on portId = %u "
           "(LAG = %u, actorFlags = [%s], partner = %s)\n",
           nowNs, sw.getName().c_str(), portId, st.lagId,
           lacpStateStr(st.actorState).c_str(),
           st.hasPartner ? st.partner.systemMac.toString().c_str() : "NONE");
  }
}

void LacpEngine::checkTimeoutsLocked(uint64_t nowNs) {
  std::vector<uint16_t> affectedLags;

  for (uint16_t pid = 1; pid < portsState.size(); ++pid) {
    LacpPortState &st = portsState[pid];
    if (!st.enabled) {
      continue;
    }

    Port &port = sw.getPort(pid);

    if (!port.isUp() && (st.hasPartner || st.isStandby ||
                         (st.actorState & lacpFlagMask(LacpFlag::SYNC)))) {
      printf("lacp::checkTimeoutsLocked()::%lu [%s] portId = %u physical link "
             "DOWN (LAG = %u)\n",
             nowNs, sw.getName().c_str(), pid, st.lagId);
      st.hasPartner = false;
      st.isStandby = false;
      st.partner = LacpPortInfo{};
      affectedLags.push_back(st.lagId);
      continue;
    }

    if (st.hasPartner && nowNs > st.lastRxTimeNs &&
        (nowNs - st.lastRxTimeNs) >= shortTimeoutNs) {
      printf("lacp::checkTimeoutsLocked()::%lu [%s] TIMEOUT: portId = %u lost "
             "LACPDU from partner = %s (3s timeout)\n",
             nowNs, sw.getName().c_str(), pid,
             st.partner.systemMac.toString().c_str());
      st.hasPartner = false;
      st.isStandby = false;
      st.partner = LacpPortInfo{};
      affectedLags.push_back(st.lagId);
    }
  }

  for (uint16_t lagId : affectedLags) {
    evaluateLagGroupLocked(lagId, nowNs);
  }
}

void LacpEngine::tick(uint64_t nowNs) {
  std::lock_guard<std::mutex> lock(mtx);

  checkTimeoutsLocked(nowNs);

  if (lastTxTimeNs == 0 || (nowNs - lastTxTimeNs) >= fastTxIntervalNs) {
    lastTxTimeNs = nowNs;

    for (uint16_t pid = 1; pid < portsState.size(); ++pid) {
      LacpPortState &st = portsState[pid];
      if (!st.enabled || !sw.getPort(pid).isUp()) {
        continue;
      }

      if (st.activeMode || st.hasPartner) {
        sendLacpPduLocked(pid, nowNs);
      }
    }
  }
}

void LacpEngine::printStatus() const {
  std::lock_guard<std::mutex> lock(mtx);

  std::printf("\n====================================== [%s] IEEE 802.3ad LACP "
              "Status ======================================\n",
              sw.getName().c_str());
  std::printf(
      "%-4s | %-4s | %-7s | %-5s | %-8s | %-24s | %-17s | %-6s | %-5s | %-5s\n",
      "Port", "LAG", "Mode", "Prio", "Role", "Actor Flags", "Partner MAC",
      "P-Port", "TX", "RX");
  std::printf("----------------------------------------------------------------"
              "-------------------------------------------\n");

  for (uint16_t pid = 1; pid < portsState.size(); ++pid) {
    const LacpPortState &st = portsState[pid];
    if (!st.enabled) {
      continue;
    }

    uint8_t readyMask = lacpFlagMask(LacpFlag::COLLECTING) |
                        lacpFlagMask(LacpFlag::DISTRIBUTING);
    const char *roleStr = "DOWN";
    if (sw.getPort(pid).isUp()) {
      if (st.isStandby) {
        roleStr = "BACKUP";
      } else if ((st.actorState & readyMask) == readyMask) {
        roleStr = "ACTIVE";
      } else {
        roleStr = "NEGOT";
      }
    }

    std::string pMac = st.hasPartner ? st.partner.systemMac.toString() : "-";
    std::string pPort =
        st.hasPartner ? std::to_string(st.partner.portNumber) : "-";

    std::printf(
        "%-4u | %-4u | %-7s | %-5u | %-8s | %-24s | %-17s | %-6s | %-5" PRIu64
        " | %-5" PRIu64 "\n",
        pid, st.lagId, st.activeMode ? "ACTIVE" : "PASSIVE", st.portPriority,
        roleStr, lacpStateStr(st.actorState).c_str(), pMac.c_str(),
        pPort.c_str(), st.txCount, st.rxCount);
  }

  std::printf("================================================================"
              "===========================================\n\n");
}