#include "SocketNode.h"
#include "Eoam.h"
#include "Lacp.h"
#include "LoopDetect.h"
#include <arpa/inet.h>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <netinet/in.h>
#include <poll.h>
#include <stdexcept>
#include <sys/socket.h>
#include <unistd.h>

namespace {

constexpr uint32_t MAGIC_FRAME = 0x53574954; // "SWIT"
constexpr uint32_t MAGIC_LINK = 0x4C494E4B;  // "LINK"
constexpr uint32_t MAGIC_UNLK = 0x554E4C4B;  // "UNLK"

uint64_t monotonicNowNs() {
  using namespace std::chrono;
  return static_cast<uint64_t>(
      duration_cast<nanoseconds>(steady_clock::now().time_since_epoch())
          .count());
}

int createUdpSocket(uint16_t requestedPort, uint16_t &assignedPort) {
  int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0) {
    throw std::runtime_error("Failed to create UDP socket");
  }

  int reuse = 1;
  ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = ::inet_addr("127.0.0.1");
  addr.sin_port = htons(requestedPort);

  if (::bind(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) < 0) {
    ::close(fd);
    throw std::runtime_error("Failed to bind UDP port " +
                             std::to_string(requestedPort));
  }

  sockaddr_in boundAddr{};
  socklen_t len = sizeof(boundAddr);
  if (::getsockname(fd, reinterpret_cast<sockaddr *>(&boundAddr), &len) == 0) {
    assignedPort = ntohs(boundAddr.sin_port);
  } else {
    assignedPort = requestedPort;
  }

  return fd;
}

template <typename T> void appendPod(std::vector<uint8_t> &buf, const T &val) {
  const uint8_t *p = reinterpret_cast<const uint8_t *>(&val);
  buf.insert(buf.end(), p, p + sizeof(T));
}

template <typename T>
bool readPod(const uint8_t *data, size_t len, size_t &offset, T &out) {
  if (offset + sizeof(T) > len) {
    return false;
  }
  std::memcpy(&out, data + offset, sizeof(T));
  offset += sizeof(T);
  return true;
}

} // namespace

std::vector<uint8_t> serializeFrame(const ethFrame_t &frame) {
  std::vector<uint8_t> buf;
  buf.reserve(64 + frame.payload.size());

  appendPod(buf, MAGIC_FRAME);
  buf.insert(buf.end(), frame.src.bytes, frame.src.bytes + 6);
  buf.insert(buf.end(), frame.dst.bytes, frame.dst.bytes + 6);
  appendPod(buf, frame.ethertype);

  uint8_t proto = static_cast<uint8_t>(frame.controlProtocol);
  appendPod(buf, proto);

  uint8_t hasVlan = frame.vlan_id.has_value() ? 1 : 0;
  uint16_t vid = frame.vlan_id.value_or(0);
  appendPod(buf, hasVlan);
  appendPod(buf, vid);
  appendPod(buf, frame.pcp);

  appendPod(buf, frame.size);
  appendPod(buf, frame.ingressTime);
  appendPod(buf, frame.egressTime);
  appendPod(buf, frame.correctionField);

  uint32_t payloadLen = static_cast<uint32_t>(frame.payload.size());
  appendPod(buf, payloadLen);
  buf.insert(buf.end(), frame.payload.begin(), frame.payload.end());

  return buf;
}

std::optional<ethFrame_t> deserializeFrame(const uint8_t *data, size_t len) {
  size_t off = 0;
  uint32_t magic = 0;
  if (!readPod(data, len, off, magic) || magic != MAGIC_FRAME) {
    return std::nullopt;
  }

  ethFrame_t frame{};
  if (off + 12 > len) {
    return std::nullopt;
  }
  std::memcpy(frame.src.bytes, data + off, 6);
  off += 6;
  std::memcpy(frame.dst.bytes, data + off, 6);
  off += 6;

  uint8_t proto = 0;
  uint8_t hasVlan = 0;
  uint16_t vid = 0;
  uint32_t payloadLen = 0;

  if (!readPod(data, len, off, frame.ethertype) ||
      !readPod(data, len, off, proto) || !readPod(data, len, off, hasVlan) ||
      !readPod(data, len, off, vid) || !readPod(data, len, off, frame.pcp) ||
      !readPod(data, len, off, frame.size) ||
      !readPod(data, len, off, frame.ingressTime) ||
      !readPod(data, len, off, frame.egressTime) ||
      !readPod(data, len, off, frame.correctionField) ||
      !readPod(data, len, off, payloadLen)) {
    return std::nullopt;
  }

  frame.controlProtocol = static_cast<ControlProtocol>(proto);
  if (hasVlan) {
    frame.vlan_id = vid;
  } else {
    frame.vlan_id = std::nullopt;
  }

  if (off + payloadLen > len) {
    return std::nullopt;
  }
  frame.payload.assign(reinterpret_cast<const char *>(data + off), payloadLen);
  return frame;
}

SwitchSocketNode::SwitchSocketNode(std::string name, MACAddress mac,
                                   uint16_t numPorts, uint16_t baseUdpPort)
    : sw(std::move(name), mac, numPorts), loopDetect(sw), eoam(sw), lacp(sw) {
  portSockets.reserve(numPorts);
  for (uint16_t pid = 1; pid <= numPorts; ++pid) {
    PortSocket ps;
    ps.portId = pid;
    uint16_t reqPort = (baseUdpPort == 0) ? 0 : (baseUdpPort + pid);
    ps.fd = createUdpSocket(reqPort, ps.localUdpPort);
    portSockets.push_back(ps);
  }
}

SwitchSocketNode::~SwitchSocketNode() {
  stop();
  for (auto &ps : portSockets) {
    if (ps.fd >= 0) {
      ::close(ps.fd);
      ps.fd = -1;
    }
  }
}

void SwitchSocketNode::timerLoop() {
  while (running.load(std::memory_order_relaxed)) {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t nowNs = static_cast<uint64_t>(ts.tv_sec) * 1'000'000'000ULL +
                     static_cast<uint64_t>(ts.tv_nsec);

    loopDetect.tick(nowNs);

    eoam.tick(nowNs);

    lacp.tick(nowNs);

    drainAllPorts();

    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
}

void SwitchSocketNode::start() {
  if (running.exchange(true)) {
    return;
  }
  rxThread = std::thread(&SwitchSocketNode::rxLoop, this);
  timerThread = std::thread(&SwitchSocketNode::timerLoop, this);
}

void SwitchSocketNode::stop() {
  if (!running.exchange(false)) {
    return;
  }
  if (timerThread.joinable()) {
    timerThread.join();
  }
  if (rxThread.joinable()) {
    rxThread.join();
  }
}

uint16_t SwitchSocketNode::getLocalUdpPort(uint16_t portId) const {
  if (portId == 0 || portId > portSockets.size()) {
    throw std::out_of_range("Invalid portId");
  }
  return portSockets[portId - 1].localUdpPort;
}

bool SwitchSocketNode::connectPort(uint16_t portId, const std::string &peerIp,
                                   uint16_t peerUdpPort) {

  if (portId == 0 || portId > portSockets.size()) {
    return false;
  }
  int fd = -1;
  PeerEndpoint p{peerIp, peerUdpPort, true};
  {
    std::lock_guard<std::mutex> lock(peerMtx);
    if (portSockets[portId - 1].peer.connected) {
      printf("[%s] Port %u is already connected to %s:%u. Disconnect first.\n",
             sw.getName().c_str(), portId,
             portSockets[portId - 1].peer.ip.c_str(),
             portSockets[portId - 1].peer.udpPort);
      return false;
    }
    portSockets[portId - 1].peer = p;
    fd = portSockets[portId - 1].fd;
  }
  sw.getPort(portId).Enable();
  sendControlPacket(fd, p, MAGIC_LINK);
  return true;
}

void SwitchSocketNode::disconnectPort(uint16_t portId) {
  if (portId == 0 || portId > portSockets.size()) {
    return;
  }
  int fd = -1;
  PeerEndpoint oldPeer;
  {
    std::lock_guard<std::mutex> lock(peerMtx);
    oldPeer = portSockets[portId - 1].peer;
    fd = portSockets[portId - 1].fd;
    portSockets[portId - 1].peer.connected = false;
    portSockets[portId - 1].peer.udpPort = 0;
    sw.getPort(portId).Disable();
  }
  if (oldPeer.connected) {
    sendControlPacket(fd, oldPeer, MAGIC_UNLK);
  }
}

void SwitchSocketNode::sendControlPacket(int fd, const PeerEndpoint &peer,
                                         uint32_t magic) {
  std::vector<uint8_t> buf;
  appendPod(buf, magic);
  sendRawToPeer(fd, peer, buf);
}

void SwitchSocketNode::sendRawToPeer(int fd, const PeerEndpoint &peer,
                                     const std::vector<uint8_t> &buf) {
  if (fd < 0 || !peer.connected || peer.udpPort == 0) {
    return;
  }
  sockaddr_in dst{};
  dst.sin_family = AF_INET;
  dst.sin_port = htons(peer.udpPort);
  ::inet_pton(AF_INET, peer.ip.c_str(), &dst.sin_addr);

  ::sendto(fd, buf.data(), buf.size(), 0, reinterpret_cast<sockaddr *>(&dst),
           sizeof(dst));
}

void SwitchSocketNode::drainAllPorts() {
  for (size_t i = 0; i < portSockets.size(); ++i) {
    uint16_t pid = portSockets[i].portId;
    Port &port = sw.getPort(pid);

    while (port.hasPendingEgress()) {
      auto frameOpt = port.dequeue();
      if (!frameOpt.has_value()) {
        break;
      }

      PeerEndpoint p;
      int fd = -1;
      {
        std::lock_guard<std::mutex> lock(peerMtx);
        p = portSockets[i].peer;
        fd = portSockets[i].fd;
      }

      if (p.connected) {
        auto raw = serializeFrame(*frameOpt);
        ioPool.enqueue([this, fd, p, raw = std::move(raw)]() {
          sendRawToPeer(fd, p, raw);
        });
      }
    }
  }
}

void SwitchSocketNode::rxLoop() {
  std::vector<pollfd> pfds(portSockets.size());
  for (size_t i = 0; i < portSockets.size(); ++i) {
    pfds[i].fd = portSockets[i].fd;
    pfds[i].events = POLLIN;
  }

  uint8_t recvBuf[4096];

  while (running) {
    int ret = ::poll(pfds.data(), pfds.size(), 50);
    if (ret <= 0) {
      continue;
    }

    for (size_t i = 0; i < pfds.size(); ++i) {
      if ((pfds[i].revents & POLLIN) == 0) {
        continue;
      }

      sockaddr_in sender{};
      socklen_t senderLen = sizeof(sender);
      ssize_t n = ::recvfrom(pfds[i].fd, recvBuf, sizeof(recvBuf), 0,
                             reinterpret_cast<sockaddr *>(&sender), &senderLen);
      if (n < 4) {
        continue;
      }

      uint32_t magic = 0;
      std::memcpy(&magic, recvBuf, sizeof(magic));

      char ipStr[INET_ADDRSTRLEN]{};
      ::inet_ntop(AF_INET, &sender.sin_addr, ipStr, sizeof(ipStr));
      uint16_t senderPort = ntohs(sender.sin_port);
      uint16_t pid = portSockets[i].portId;

      if (magic == MAGIC_LINK) {
        std::lock_guard<std::mutex> lock(peerMtx);
        portSockets[i].peer = PeerEndpoint{ipStr, senderPort, true};
        sw.getPort(pid).Enable();
        printf("\n[%s] Port %u auto-linked with %s:%u\n", sw.getName().c_str(),
               pid, ipStr, senderPort);
        continue;
      }

      if (magic == MAGIC_UNLK) {
        std::lock_guard<std::mutex> lock(peerMtx);
        portSockets[i].peer.connected = false;
        portSockets[i].peer.udpPort = 0;
        sw.getPort(pid).Disable();
        printf("\n[%s] Port %u unlinked by peer %s:%u\n", sw.getName().c_str(),
               pid, ipStr, senderPort);
        continue;
      }

      auto frameOpt = deserializeFrame(recvBuf, static_cast<size_t>(n));
      if (!frameOpt.has_value()) {
        continue;
      }

      uint64_t nowNs = monotonicNowNs();
      sw.receiveFrame(pid, std::move(*frameOpt), nowNs);
      drainAllPorts();
    }
  }
}

void SwitchSocketNode::printInfo() const {
  std::lock_guard<std::mutex> lock(peerMtx);
  printf("\n================ Switch Node Info ================\n");
  printf("Name : %s\n", sw.getName().c_str());
  printf("MAC  : %s\n", sw.getMACAddress().toString().c_str());
  printf("Ports: %u\n", sw.getNumPorts());
  printf("--------------------------------------------------\n");
  printf("%-6s | %-18s | %-18s\n", "Port", "Local Socket", "Connected Peer");
  printf("--------------------------------------------------\n");
  for (const auto &ps : portSockets) {
    char localStr[32];
    snprintf(localStr, sizeof(localStr), "127.0.0.1:%u", ps.localUdpPort);
    if (ps.peer.connected) {
      printf("%-6u | %-18s | %s:%u\n", ps.portId, localStr, ps.peer.ip.c_str(),
             ps.peer.udpPort);
    } else {
      printf("%-6u | %-18s | (disconnected)\n", ps.portId, localStr);
    }
  }
  printf("==================================================\n");
}

HostSocketNode::HostSocketNode(std::string name, MACAddress mac,
                               uint16_t listenUdpPort)
    : host(std::move(name), mac) {
  printf("HostSocketNode::HostSocketNode() mac = %s\n", mac.toString().c_str());
  sockFd = createUdpSocket(listenUdpPort, localUdpPort);
}

HostSocketNode::~HostSocketNode() {
  stop();
  if (sockFd >= 0) {
    ::close(sockFd);
    sockFd = -1;
  }
}

void HostSocketNode::start() {
  if (running.exchange(true)) {
    return;
  }
  rxThread = std::thread(&HostSocketNode::rxLoop, this);
}

void HostSocketNode::stop() {
  if (!running.exchange(false)) {
    return;
  }
  if (rxThread.joinable()) {
    rxThread.join();
  }
}

bool HostSocketNode::connectTo(const std::string &peerIp,
                               uint16_t peerUdpPort) {
  PeerEndpoint p{peerIp, peerUdpPort, true};
  {
    std::lock_guard<std::mutex> lock(peerMtx);
    peer = p;
  }
  sendControlPacket(p, MAGIC_LINK);
  return true;
}

void HostSocketNode::disconnect() {
  PeerEndpoint oldPeer;
  {
    std::lock_guard<std::mutex> lock(peerMtx);
    oldPeer = peer;
    peer.connected = false;
    peer.udpPort = 0;
  }
  if (oldPeer.connected) {
    sendControlPacket(oldPeer, MAGIC_UNLK);
  }
}

void HostSocketNode::sendControlPacket(const PeerEndpoint &p, uint32_t magic) {
  if (sockFd < 0 || !p.connected || p.udpPort == 0) {
    return;
  }
  std::vector<uint8_t> buf;
  appendPod(buf, magic);

  sockaddr_in dst{};
  dst.sin_family = AF_INET;
  dst.sin_port = htons(p.udpPort);
  ::inet_pton(AF_INET, p.ip.c_str(), &dst.sin_addr);

  ::sendto(sockFd, buf.data(), buf.size(), 0,
           reinterpret_cast<sockaddr *>(&dst), sizeof(dst));
}

bool HostSocketNode::sendFrame(const ethFrame_t &frame) {
  PeerEndpoint p;
  {
    std::lock_guard<std::mutex> lock(peerMtx);
    p = peer;
  }
  if (!p.connected || p.udpPort == 0) {
    printf("[%s] Not connected to any peer! Use: connect <ip> <port>\n",
           host.getName().c_str());
    return false;
  }

  auto raw = serializeFrame(frame);
  sockaddr_in dst{};
  dst.sin_family = AF_INET;
  dst.sin_port = htons(p.udpPort);
  ::inet_pton(AF_INET, p.ip.c_str(), &dst.sin_addr);

  ssize_t sent = ::sendto(sockFd, raw.data(), raw.size(), 0,
                          reinterpret_cast<sockaddr *>(&dst), sizeof(dst));
  return sent > 0;
}

void HostSocketNode::rxLoop() {
  pollfd pfd{};
  pfd.fd = sockFd;
  pfd.events = POLLIN;

  uint8_t recvBuf[4096];

  while (running) {
    int ret = ::poll(&pfd, 1, 50);
    if (ret <= 0 || (pfd.revents & POLLIN) == 0) {
      continue;
    }

    sockaddr_in sender{};
    socklen_t senderLen = sizeof(sender);
    ssize_t n = ::recvfrom(sockFd, recvBuf, sizeof(recvBuf), 0,
                           reinterpret_cast<sockaddr *>(&sender), &senderLen);
    if (n < 4) {
      continue;
    }

    uint32_t magic = 0;
    std::memcpy(&magic, recvBuf, sizeof(magic));

    char ipStr[INET_ADDRSTRLEN]{};
    ::inet_ntop(AF_INET, &sender.sin_addr, ipStr, sizeof(ipStr));
    uint16_t senderPort = ntohs(sender.sin_port);

    if (magic == MAGIC_LINK) {
      std::lock_guard<std::mutex> lock(peerMtx);
      peer = PeerEndpoint{ipStr, senderPort, true};
      printf("\n[%s] Auto-linked with %s:%u\n", host.getName().c_str(), ipStr,
             senderPort);
      continue;
    }

    if (magic == MAGIC_UNLK) {
      std::lock_guard<std::mutex> lock(peerMtx);
      peer.connected = false;
      peer.udpPort = 0;
      printf("\n[%s] Unlinked by peer %s:%u\n", host.getName().c_str(), ipStr,
             senderPort);
      continue;
    }

    auto frameOpt = deserializeFrame(recvBuf, static_cast<size_t>(n));
    if (!frameOpt.has_value()) {
      continue;
    }

    uint64_t nowNs = monotonicNowNs();
    auto reply = host.receiveFrame(*frameOpt, nowNs);
    if (reply.has_value()) {
      sendFrame(*reply);
    }
  }
}

void HostSocketNode::printInfo() const {
  std::lock_guard<std::mutex> lock(peerMtx);
  printf("\n================ EndHost Node Info ================\n");
  printf("Name        : %s\n", host.getName().c_str());
  printf("MAC         : %s\n", host.getMACAddress().toString().c_str());
  printf("Local Socket: 127.0.0.1:%u\n", localUdpPort);
  if (peer.connected) {
    printf("Peer Socket : %s:%u\n", peer.ip.c_str(), peer.udpPort);
  } else {
    printf("Peer Socket : (disconnected)\n");
  }
  printf("===================================================\n");
}
