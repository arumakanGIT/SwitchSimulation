#include "Simulator.h"
#include "EndHost.h"
#include "Switch.h"
#include "Types.h"
#include <cstdio>
#include <memory>
#include <stdexcept>

Switch &Simulator::addSwitch(const std::string &name, MACAddress mac,
                             uint16_t numPorts) {
  if (switches.find(name) != switches.end()) {
    throw std::invalid_argument("switch already exists");
  }

  auto [it, _] =
      switches.emplace(name, std::make_unique<Switch>(name, mac, numPorts));
  return *it->second;
}

EndHost &Simulator::addHost(const std::string &name, MACAddress mac) {
  if (hosts.find(name) != hosts.end()) {
    throw std::invalid_argument("host already exists");
  }

  auto [it, _] = hosts.emplace(name, std::make_unique<EndHost>(name, mac));
  return *it->second;
}

Switch &Simulator::getSwitch(const std::string &name) {
  auto it = switches.find(name);
  if (it == switches.end()) {
    throw std::out_of_range("Switch not found: " + name);
  }
  return *it->second;
}

EndHost &Simulator::getHost(const std::string &name) {
  auto it = hosts.find(name);

  if (it == hosts.end()) {
    throw std::out_of_range("Host not found" + name);
  }

  return *it->second;
}

const Link *Simulator::findLinkFor(const EndPoint &ep) const {
  for (const auto &link : links) {
    if (link.a == ep || link.b == ep) {
      return &link;
    }
  }
  return nullptr;
}

void Simulator::connect(const EndPoint &a, const EndPoint &b,
                        uint64_t delayNs) {
  if (a == b) {
    return;
  }

  if (a.isSwitch) {
    getSwitch(a.name).getPort(a.portId);
  } else {
    getHost(a.name);
  }

  if (b.isSwitch) {
    getSwitch(b.name).getPort(b.portId);
  } else {
    getHost(b.name);
  }

  if (findLinkFor(a) != nullptr || findLinkFor(b) != nullptr) {
    return;
  }

  links.push_back(Link{a, b, true, delayNs});

  if (a.isSwitch) {
    switches.at(a.name)->getPort(a.portId).Enable();
  }
  if (b.isSwitch) {
    switches.at(b.name)->getPort(b.portId).Enable();
  }
}

void Simulator::setLinkUp(const EndPoint &ep, bool up) {
  for (auto &l : links) {
    if (l.a == ep || l.b == ep) {
      l.isUp = up;
      printf("In setLinkUp, Link details:\nLink between: %s <-> %s\nnow "
             "isUp() = %s\n",
             l.a.name.c_str(), l.b.name.c_str(), l.isUp ? "true" : "false");

      if (l.a.isSwitch) {
        if (up) {
          getSwitch(l.a.name).getPort(l.a.portId).Enable();
        } else {
          getSwitch(l.a.name).getPort(l.a.portId).Disable();
        }
      }

      if (l.b.isSwitch) {
        if (up) {
          getSwitch(l.b.name).getPort(l.b.portId).Enable();
        } else {
          getSwitch(l.b.name).getPort(l.b.portId).Disable();
        }
      }
      return;
    }
  }
  throw std::out_of_range("No link found for the given endpoint");
}

void Simulator::scheduleAfter(uint64_t delayNs, std::function<void()> action) {
  eventQueue.push(
      SimEvent{currentTime + delayNs, nextSeqId++, std::move(action)});
}

void Simulator::sendFromHost(const std::string &hostName, ethFrame_t frame) {
  EndPoint srcEp{false, hostName, 0};
  const Link *link = findLinkFor(srcEp);
  if (link == nullptr || !link->isUp) {
    return;
  }

  EndPoint peer = (link->a == srcEp) ? link->b : link->a;

  scheduleAfter(link->delayNs, [this, peer, f = std::move(frame)]() mutable {
    deliverToEndPoint(peer, std::move(f));
  });
}

void Simulator::deliverToEndPoint(const EndPoint &dst, ethFrame_t frame) {
  if (dst.isSwitch) {
    switches.at(dst.name)->receiveFrame(dst.portId, std::move(frame),
                                        currentTime);
  } else {
    std::optional<ethFrame_t> rep =
        hosts.at(dst.name)->receiveFrame(frame, currentTime);

    if (rep.has_value()) {
      sendFromHost(dst.name, std::move(*rep));
    }
  }
}

void Simulator::drainAllSwitchQueues() {
  for (auto &[swName, swPtr] : switches) {
    for (uint16_t pid = 1; pid <= swPtr->getNumPorts(); ++pid) {
      Port &port = swPtr->getPort(pid);
      while (port.hasPendingEgress()) {
        auto frameOpt = port.dequeue();
        if (!frameOpt.has_value()) {
          break;
        }

        EndPoint srcEp{true, swName, pid};
        const Link *link = findLinkFor(srcEp);
        if (link != nullptr && link->isUp) {
          EndPoint peer = (link->a == srcEp) ? link->b : link->a;
          uint64_t delay = link->delayNs;
          ethFrame_t outFrame = std::move(*frameOpt);

          scheduleAfter(delay, [this, peer, f = std::move(outFrame)]() mutable {
            deliverToEndPoint(peer, std::move(f));
          });
        }
      }
    }
  }
}

void Simulator::step(uint64_t deltaNs) {
  uint64_t targetTime = currentTime + deltaNs;

  drainAllSwitchQueues();

  while (!eventQueue.empty() && eventQueue.top().executeAtNs <= targetTime) {
    SimEvent ev = std::move(const_cast<SimEvent &>(eventQueue.top()));
    eventQueue.pop();

    currentTime = ev.executeAtNs;
    ev.action();

    drainAllSwitchQueues();
  }

  currentTime = targetTime;
}