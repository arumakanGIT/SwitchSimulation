#include "Simulator.h"
#include <cinttypes>
#include <cstdio>
// #include "Logger.hpp"

int main() {
  Simulator sim;

  auto &sw1 =
      sim.addSwitch("SW1", MACAddress{{0x02, 0x00, 0x00, 0x00, 0x01, 0x00}}, 4);

  auto &pc1 =
      sim.addHost("PC1", MACAddress{{0x02, 0x00, 0x00, 0x00, 0x00, 0x01}});
  auto &pc2 =
      sim.addHost("PC2", MACAddress{{0x02, 0x00, 0x00, 0x00, 0x00, 0x02}});
  auto &pc3 =
      sim.addHost("PC3", MACAddress{{0x02, 0x00, 0x00, 0x00, 0x00, 0x03}});

  sim.connect(EndPoint{false, "PC1", 0}, EndPoint{true, "SW1", 1}, 100);
  sim.connect(EndPoint{false, "PC2", 0}, EndPoint{true, "SW1", 2}, 100);
  sim.connect(EndPoint{false, "PC3", 0}, EndPoint{true, "SW1", 3}, 100);

  sw1.addMirrorSession(4, 1, MirrorDirection::BOTH);

  printf("=== Test 1: First Ping (Expect Flooding) ===\n");
  sim.sendFromHost("PC1", pc1.createPingFrame(pc2.getMACAddress()));
  
  sim.step(1000);

  printf("\n=== Test 2: Second Ping (Expect Direct Unicast) ===\n");
  sim.sendFromHost("PC1", pc1.createPingFrame(pc2.getMACAddress()));
  sim.step(1000);

  printf("\n=== SW1 MAC Address Table ===\n");
  for (const auto &[key, entry] : sw1.getMacTable()) {
    printf("VLAN: %-4u | MAC: %s | Port: %u | LastSeen: %" PRIu64 " ns\n",
           key.first, key.second.toString().c_str(), entry.portId,
           entry.lastSeenNs);
  }

  printf("\n=== SW1 Port Counters ===\n");
  for (uint16_t pid = 1; pid <= sw1.getNumPorts(); ++pid) {
    const auto &c = sw1.getPort(pid).counters();
    printf("Port %u -> RX: %" PRIu64 " frames (%" PRIu64 " B) | "
           "TX: %" PRIu64 " frames (%" PRIu64 " B) | DropVLAN: %" PRIu64 "\n",
           pid, c.rxFrames, c.rxBytes, c.txFrames, c.txBytes, c.droppedVlan);
  }

  return 0;
}