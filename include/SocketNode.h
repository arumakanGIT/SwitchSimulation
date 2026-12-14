#ifndef SOCKET_NODE_H
#define SOCKET_NODE_H

#include "EndHost.h"
#include "Switch.h"
#include "ThreadPool.h"
#include "Types.h"
#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

struct PeerEndpoint {
  std::string ip = "127.0.0.1";
  uint16_t udpPort = 0;
  bool connected = false;
};

// Serialization helpers for ethFrame_t over UDP
std::vector<uint8_t> serializeFrame(const ethFrame_t &frame);
std::optional<ethFrame_t> deserializeFrame(const uint8_t *data, size_t len);

// ============================================================================
// Switch Socket Node (1 UDP socket per switch port)
// ============================================================================
class SwitchSocketNode {
public:
  SwitchSocketNode(std::string name, MACAddress mac, uint16_t numPorts,
                   uint16_t baseUdpPort = 0);
  ~SwitchSocketNode();

  void start();
  void stop();

  bool connectPort(uint16_t portId, const std::string &peerIp,
                   uint16_t peerUdpPort);
  void disconnectPort(uint16_t portId);

  void printInfo() const;

  Switch &getSwitch() { return sw; }
  const Switch &getSwitch() const { return sw; }
  uint16_t getLocalUdpPort(uint16_t portId) const;

private:
  struct PortSocket {
    uint16_t portId = 0;
    int fd = -1;
    uint16_t localUdpPort = 0;
    PeerEndpoint peer;
  };

  void rxLoop();
  void drainAllPorts();
  void sendRawToPeer(int fd, const PeerEndpoint &peer,
                     const std::vector<uint8_t> &buf);
  void sendControlPacket(int fd, const PeerEndpoint &peer, uint32_t magic);

  Switch sw;
  std::vector<PortSocket> portSockets;
  mutable std::mutex peerMtx;

  std::atomic<bool> running{false};
  std::thread rxThread;
  ThreadPool ioPool{4};
};

// ============================================================================
// EndHost Socket Node (1 UDP socket for the host NIC)
// ============================================================================
class HostSocketNode {
public:
  HostSocketNode(std::string name, MACAddress mac, uint16_t listenUdpPort = 0);
  ~HostSocketNode();

  void start();
  void stop();

  bool connectTo(const std::string &peerIp, uint16_t peerUdpPort);
  void disconnect();

  bool sendFrame(const ethFrame_t &frame);
  void printInfo() const;

  EndHost &getHost() { return host; }
  const EndHost &getHost() const { return host; }
  uint16_t getLocalUdpPort() const { return localUdpPort; }

private:
  void rxLoop();
  void sendControlPacket(const PeerEndpoint &p, uint32_t magic);

  EndHost host;
  int sockFd = -1;
  uint16_t localUdpPort = 0;
  PeerEndpoint peer;
  mutable std::mutex peerMtx;

  std::atomic<bool> running{false};
  std::thread rxThread;
};

#endif // SOCKET_NODE_H
