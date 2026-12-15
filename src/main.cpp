#include "LoopDetect.h"
#include "NodeCli.h"
#include "Simulator.h"
#include "SocketNode.h"
#include <cinttypes>
#include <cstdio>
#include <iostream>
#include <random>
#include <string>

static void runLocalSimulatorDemo() {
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

  sw1.printMacTable();

  printf("\n=== SW1 Port Counters ===\n");
  for (uint16_t pid = 1; pid <= sw1.getNumPorts(); ++pid) {
    const auto &c = sw1.getPort(pid).counters();
    printf("Port %u -> RX: %" PRIu64 " frames (%" PRIu64 " B) | "
           "TX: %" PRIu64 " frames (%" PRIu64 " B) | DropVLAN: %" PRIu64 "\n",
           pid, c.rxFrames, c.rxBytes, c.txFrames, c.txBytes, c.droppedVlan);
  }
}

static std::string promptLine(const std::string &msg,
                              const std::string &defVal) {
  printf("%s [%s]: ", msg.c_str(), defVal.c_str());
  fflush(stdout);
  std::string input;
  if (!std::getline(std::cin, input) || input.empty()) {
    return defVal;
  }
  return input;
}

static std::string generateRandomUnicastMac() {
  std::random_device rd;
  std::mt19937 gen(rd());
  std::uniform_int_distribution<unsigned int> dist(1, 254);

  char buf[18];
  snprintf(buf, sizeof(buf), "2c:fd:a1:%02x:%02x:%02x", dist(gen), dist(gen),
           dist(gen));
  return std::string(buf);
}

int main() {
  printf("========================================\n");
  printf("   SwitchSimulation - Node Launcher\n");
  printf("========================================\n");
  printf("Select node role:\n");
  printf("  1) Switch (Multi-Port UDP + ThreadPool)\n");
  printf("  2) EndHost (Client NIC)\n");
  printf("  3) Built-in Single-Process Simulator Demo\n");

  std::string choice = promptLine("Choice", "1");

  try {
    if (choice == "1") {
      std::string name = promptLine("Switch Name", "SW1");
      uint16_t numPorts =
          static_cast<uint16_t>(std::stoi(promptLine("Number of Ports", "4")));
      uint16_t basePort = static_cast<uint16_t>(
          std::stoi(promptLine("Base UDP Port (0 = auto)", "10000")));
      std::string macAddress = generateRandomUnicastMac();
      std::string macStr = promptLine("Switch MAC", macAddress);

      MACAddress mac{};
      if (!parseMacAddress(macStr, mac)) {
        printf("Invalid MAC format, using default %s\n", macStr.c_str());
      }
      printf("mac address = %s \n", mac.toString().c_str());

      SwitchSocketNode node(name, mac, numPorts, basePort);
      node.start();
      node.printInfo();
      runSwitchCli(node);
      node.stop();
    } else if (choice == "2") {
      std::string name = promptLine("Host Name", "PC1");
      uint16_t udpPort = static_cast<uint16_t>(
          std::stoi(promptLine("Local UDP Port (0 = auto)", "0")));
      std::string macAddress = generateRandomUnicastMac();
      std::string macStr = promptLine("Host MAC", macAddress);
      MACAddress mac{};
      parseMacAddress(macStr, mac);
      printf("main::main() macStr = %s\n", macStr.c_str());
      printf("main::main() macAddress = %s\n", macAddress.c_str());
      printf("main::main() mac = %s\n", mac.toString().c_str());
      if (!parseMacAddress(macStr, mac)) {
        printf("Invalid MAC format, using default %s\n", macAddress.c_str());
      }

      HostSocketNode node(name, mac, udpPort);
      node.start();
      node.printInfo();
      runHostCli(node);
      node.stop();
    } else if (choice == "3") {
      runLocalSimulatorDemo();
    } else {
      printf("Invalid selection.\n");
      return 1;
    }
  } catch (const std::exception &e) {
    printf("Fatal error: %s\n", e.what());
    return 1;
  }

  return 0;
}
