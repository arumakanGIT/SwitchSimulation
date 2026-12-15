#include "NodeCli.h"
#include <cinttypes>
#include <cstdio>
#include <iostream>
#include <set>
#include <sstream>
#include <vector>

bool parseMacAddress(const std::string &str, MACAddress &out) {
  unsigned int b[6];
  if (std::sscanf(str.c_str(), "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2], &b[3],
                  &b[4], &b[5]) != 6) {
    return false;
  }
  for (int i = 0; i < 6; ++i) {
    if (b[i] > 0xFF) {
      return false;
    }
    out.bytes[i] = static_cast<uint8_t>(b[i]);
  }
  return true;
}

namespace {

std::vector<std::string> splitTokens(const std::string &line) {
  std::istringstream iss(line);
  std::vector<std::string> tokens;
  std::string tok;
  while (iss >> tok) {
    tokens.push_back(tok);
  }
  return tokens;
}

const char *portModeStr(PortMode m) {
  switch (m) {
  case PortMode::ACCESS:
    return "ACCESS";
  case PortMode::TRUNK:
    return "TRUNK";
  case PortMode::HYBRID:
    return "HYBRID";
  }
  return "UNKNOWN";
}

void printSwitchHelp() {
  printf(
      "\nSwitch CLI Commands:\n"
      "  info                                   - Show switch MAC and UDP "
      "sockets\n"
      "  connect <port> <udp_port>              - Link port to "
      "127.0.0.1:<udp_port>\n"
      "  connect <port> <ip> <udp_port>         - Link port to "
      "<ip>:<udp_port>\n"
      "  disconnect <port>                      - Unlink port\n"
      "  show mac                               - Print MAC address table\n"
      "  show port                              - Print all port status & "
      "counters\n"
      "  vlan add <vid>                         - Add VLAN to switch database\n"
      "  vlan del <vid>                         - Remove VLAN from switch "
      "database\n"
      "  port access <port> <vid>               - Configure port as ACCESS\n"
      "  port trunk <port> <pvid> <v1,v2,...>   - Configure port as TRUNK\n"
      "  port up <port> | port down <port>      - Enable/Disable port\n"
      "  mirror add <mon> <src> <rx|tx|both>    - Add SPAN mirror session\n"
      "  mirror clear <mon>                     - Clear SPAN mirror session\n"
      "  mac flush [vid]                        - Flush dynamic MAC entries\n"
      "  help                                   - Show this help\n"
      "  quit | exit                            - Stop node and exit\n\n");
  printf("  loopdetect enable <port|all>           - Enable loop detection on "
         "port(s)\n");
  printf("  loopdetect disable <port|all>          - Disable loop detection on "
         "port(s)\n");
  printf("  show loopdetect                        - Show loop detection "
         "status & counters\n");
  printf("  eoam enable <port|all>                 - Enable IEEE 802.3ah Link "
         "OAM\n");
  printf("  eoam disable <port|all>                - Disable IEEE 802.3ah Link "
         "OAM\n");
  printf("  eoam fault <port> <on|off>             - Simulate unidirectional "
         "Link Fault\n");
  printf("  eoam dying-gasp <port>                 - Send emergency Dying Gasp "
         "OAMPDU\n");
  printf("  eoam loopback <port> <on|off>          - Enable/Disable Remote "
         "Loopback on peer\n");
  printf("  show eoam                              - Show EOAM discovery & "
         "fault status\n");
  printf("  lag add <lag_id> <port> [active|passive] [prio] - Add port to LAG "
         "(lower prio = primary)\n");
  printf("  lag del <port>                                  - Remove port from "
         "LAG\n");
  printf("  lag max-active <lag_id> <count>                 - Set max active "
         "links (0 = unlimited)\n");
  printf("  lag prio <port> <priority>                      - Set port "
         "priority (lower = preferred)\n");
  printf("  show lacp                                       - Show LACP "
         "negotiation & Active/Backup roles\n");
}

void printHostHelp() {
  printf("\nEndHost CLI Commands:\n"
         "  info                                   - Show host MAC, local & "
         "peer sockets\n"
         "  connect <udp_port>                     - Link to "
         "127.0.0.1:<udp_port>\n"
         "  connect <ip> <udp_port>                - Link to <ip>:<udp_port>\n"
         "  disconnect                             - Unlink from peer\n"
         "  ping <dst_mac> [pcp]                   - Send PING_REQ to dst MAC\n"
         "  send <dst_mac> <message...>            - Send custom payload to "
         "dst MAC\n"
         "  broadcast <message...>                 - Send broadcast frame "
         "(ff:ff:ff:ff:ff:ff)\n"
         "  vlan <vid|none>                        - Set or clear host default "
         "VLAN tag\n"
         "  stats                                  - Show RX/TX counters\n"
         "  help                                   - Show this help\n"
         "  quit | exit                            - Stop node and exit\n\n");
}

} // namespace

void runSwitchCli(SwitchSocketNode &node) {
  Switch &sw = node.getSwitch();
  printSwitchHelp();

  std::string line;
  while (true) {
    printf("%s> ", sw.getName().c_str());
    fflush(stdout);

    if (!std::getline(std::cin, line)) {
      break;
    }

    auto args = splitTokens(line);
    if (args.empty()) {
      continue;
    }

    const std::string &cmd = args[0];

    try {
      if (cmd == "quit" || cmd == "exit") {
        break;
      } else if (cmd == "help") {
        printSwitchHelp();
      } else if (cmd == "info") {
        node.printInfo();
      } else if (cmd == "connect") {
        if (args.size() == 3) {
          uint16_t pid = static_cast<uint16_t>(std::stoi(args[1]));
          uint16_t peerPort = static_cast<uint16_t>(std::stoi(args[2]));
          if (node.connectPort(pid, "127.0.0.1", peerPort)) {
            printf("Connected port %u -> 127.0.0.1:%u\n", pid, peerPort);
          } else {
            printf("Invalid port number.\n");
          }
        } else if (args.size() == 4) {
          uint16_t pid = static_cast<uint16_t>(std::stoi(args[1]));
          uint16_t peerPort = static_cast<uint16_t>(std::stoi(args[3]));
          if (node.connectPort(pid, args[2], peerPort)) {
            printf("Connected port %u -> %s:%u\n", pid, args[2].c_str(),
                   peerPort);
          } else {
            printf("Invalid port number.\n");
          }
        } else {
          printf("Usage: connect <port> [ip] <udp_port>\n");
        }
      } else if (cmd == "disconnect" && args.size() == 2) {
        uint16_t pid = static_cast<uint16_t>(std::stoi(args[1]));
        node.disconnectPort(pid);
        printf("Disconnected port %u\n", pid);
      } else if (cmd == "show" && args.size() >= 2) {
        if (args[1] == "mac") {
          sw.printMacTable();
        } else if (args[1] == "port") {
          printf("\nPort | Link  | FwState    | Mode   | PVID | RX Fr  | TX Fr "
                 " | DropVLAN\n");
          printf("-------------------------------------------------------------"
                 "----------\n");
          for (uint16_t pid = 1; pid <= sw.getNumPorts(); ++pid) {
            Port &p = sw.getPort(pid);
            const auto &c = p.getCounter();
            printf("%-4u | %-5s | %-10s | %-6s | %-4u | %-6" PRIu64
                   " | %-6" PRIu64 " | %" PRIu64 "\n",
                   pid, p.isUp() ? "UP" : "DOWN",
                   Port::forwardingStateStr(p.getForwardingState()),
                   portModeStr(p.getPortMode()), p.getPVID(), c.rxFrames,
                   c.txFrames, c.droppedVlan);
          }
          printf("\n");
        } else if (args[1] == "loopdetect") {
          node.getLoopDetect().printStatus();
        } else if (args[1] == "eoam") {
          node.getEoam().printStatus();
        } else if (args[1] == "lacp") {
          node.getLacp().printStatus();
        }
      } else if (cmd == "vlan" && args.size() == 3) {
        uint16_t vid = static_cast<uint16_t>(std::stoi(args[2]));
        if (args[1] == "add") {
          sw.addVlan(vid);
          printf("VLAN %u added.\n", vid);
        } else if (args[1] == "del") {
          sw.removeVlan(vid);
          printf("VLAN %u removed.\n", vid);
        }
      } else if (cmd == "port" && args.size() >= 3) {
        uint16_t pid = static_cast<uint16_t>(std::stoi(args[2]));
        if (args[1] == "up") {
          sw.getPort(pid).Enable();
          printf("Port %u enabled.\n", pid);
        } else if (args[1] == "down") {
          sw.getPort(pid).Disable();
          printf("Port %u disabled.\n", pid);
        } else if (args[1] == "access" && args.size() == 4) {
          uint16_t vid = static_cast<uint16_t>(std::stoi(args[3]));
          sw.addVlan(vid);
          sw.getPort(pid).configureACCESS(vid);
          printf("Port %u set to ACCESS VLAN %u.\n", pid, vid);
        } else if (args[1] == "trunk" && args.size() == 5) {
          uint16_t nativeVid = static_cast<uint16_t>(std::stoi(args[3]));
          std::set<uint16_t> allowed;
          std::stringstream ss(args[4]);
          std::string item;
          while (std::getline(ss, item, ',')) {
            if (!item.empty()) {
              uint16_t v = static_cast<uint16_t>(std::stoi(item));
              sw.addVlan(v);
              allowed.insert(v);
            }
          }
          sw.addVlan(nativeVid);
          sw.getPort(pid).configureTRUNK(nativeVid, allowed, false);
          printf("Port %u set to TRUNK (native=%u).\n", pid, nativeVid);
        }
      } else if (cmd == "mirror" && args.size() >= 3) {
        if (args[1] == "add" && args.size() == 5) {
          uint16_t mon = static_cast<uint16_t>(std::stoi(args[2]));
          uint16_t src = static_cast<uint16_t>(std::stoi(args[3]));
          MirrorDirection dir = MirrorDirection::BOTH;
          if (args[4] == "rx")
            dir = MirrorDirection::RX;
          else if (args[4] == "tx")
            dir = MirrorDirection::TX;
          sw.addMirrorSession(mon, src, dir);
          printf("Mirror session added (mon=%u, src=%u).\n", mon, src);
        } else if (args[1] == "clear" && args.size() == 3) {
          uint16_t mon = static_cast<uint16_t>(std::stoi(args[2]));
          sw.clearMirrorSession(mon);
          printf("Mirror session cleared for monitor port %u.\n", mon);
        }
      } else if (cmd == "mac" && args.size() >= 2 && args[1] == "flush") {

        if (args.size() == 3) {
          sw.flushMacTable(static_cast<uint16_t>(std::stoi(args[2])));
        } else {
          sw.flushMacTable(std::nullopt);
        }
      } else if (cmd == "loopdetect" && args.size() == 3) {
        if (args[1] == "enable") {
          if (args[2] == "all") {
            node.getLoopDetect().enableAll();
            printf("Loop detection enabled on all ports.\n");
          } else {
            uint16_t pid = static_cast<uint16_t>(std::stoi(args[2]));
            if (pid == 0 || pid > sw.getNumPorts()) {
              printf("Invalid port number.\n");
            } else {
              node.getLoopDetect().enablePort(pid);
              printf("Loop detection enabled on port %u.\n", pid);
            }
          }
        } else if (args[1] == "disable") {
          if (args[2] == "all") {
            node.getLoopDetect().disableAll();
            printf("Loop detection disabled on all ports.\n");
          } else {
            uint16_t pid = static_cast<uint16_t>(std::stoi(args[2]));
            if (pid == 0 || pid > sw.getNumPorts()) {
              printf("Invalid port number.\n");
            } else {
              node.getLoopDetect().disablePort(pid);
              printf("Loop detection disabled on port %u.\n", pid);
            }
          }
        } else {
          printf("Usage: loopdetect <enable|disable> <port|all>\n");
        }
      } else if (cmd == "eoam" && args.size() >= 3) {
        if (args[1] == "enable" && args.size() == 3) {
          if (args[2] == "all") {
            node.getEoam().enableAll();
            printf("EOAM enabled on all ports.\n");
          } else {
            uint16_t pid = static_cast<uint16_t>(std::stoi(args[2]));
            if (pid == 0 || pid > sw.getNumPorts()) {
              printf("Invalid port number.\n");
            } else {
              node.getEoam().enablePort(pid);
              printf("EOAM enabled on port %u.\n", pid);
            }
          }
        } else if (args[1] == "disable" && args.size() == 3) {
          if (args[2] == "all") {
            node.getEoam().disableAll();
            printf("EOAM disabled on all ports.\n");
          } else {
            uint16_t pid = static_cast<uint16_t>(std::stoi(args[2]));
            if (pid == 0 || pid > sw.getNumPorts()) {
              printf("Invalid port number.\n");
            } else {
              node.getEoam().disablePort(pid);
              printf("EOAM disabled on port %u.\n", pid);
            }
          }
        } else if (args[1] == "fault" && args.size() == 4) {
          uint16_t pid = static_cast<uint16_t>(std::stoi(args[2]));
          if (pid == 0 || pid > sw.getNumPorts()) {
            printf("Invalid port number.\n");
          } else if (args[3] == "on" || args[3] == "off") {
            bool fault = (args[3] == "on");
            node.getEoam().setLinkFault(pid, fault);
            printf("EOAM Link Fault on port %u set to %s.\n", pid,
                   fault ? "ON" : "OFF");
          } else {
            printf("Usage: eoam fault  <on|off>\n");
          }
        } else if (args[1] == "dying-gasp" && args.size() == 3) {
          uint16_t pid = static_cast<uint16_t>(std::stoi(args[2]));
          if (pid == 0 || pid > sw.getNumPorts()) {
            printf("Invalid port number.\n");
          } else {
            node.getEoam().sendDyingGasp(pid);
            printf("EOAM Dying Gasp sent on port %u.\n", pid);
          }
        } else if (args[1] == "loopback" && args.size() == 4) {
          uint16_t pid = static_cast<uint16_t>(std::stoi(args[2]));
          if (pid == 0 || pid > sw.getNumPorts()) {
            printf("Invalid port number.\n");
          } else if (args[3] == "on" || args[3] == "off") {
            bool enable = (args[3] == "on");
            node.getEoam().setRemoteLoopback(pid, enable);
            printf("EOAM Remote Loopback request (%s) sent on port %u.\n",
                   enable ? "ENABLE" : "DISABLE", pid);
          } else {
            printf("Usage: eoam loopback  <on|off>\n");
          }
        } else {
          printf("Usage:\n"
                 "  eoam <enable|disable> <port|all>\n"
                 "  eoam fault  <on|off>\n"
                 "  eoam dying-gasp \n"
                 "  eoam loopback  <on|off>\n");
        }
      } else if (cmd == "lag" && args.size() >= 3) {
        if (args[1] == "add" && args.size() >= 4 && args.size() <= 6) {
          uint16_t lagId = static_cast<uint16_t>(std::stoi(args[2]));
          uint16_t pid = static_cast<uint16_t>(std::stoi(args[3]));
          bool isActive = true;
          uint16_t prio = 32768;

          if (args.size() >= 5) {
            if (args[4] == "active") {
              isActive = true;
            } else if (args[4] == "passive") {
              isActive = false;
            } else {
              printf("Usage: lag add <lag_id> <port> [active|passive] "
                     "[priority]\n");
              return;
            }
          }
          if (args.size() == 6) {
            prio = static_cast<uint16_t>(std::stoi(args[5]));
          }

          if (lagId == 0 || pid == 0 || pid > sw.getNumPorts()) {
            printf("Invalid LAG ID or port number.\n");
          } else {
            node.getLacp().addPortToLag(pid, lagId, isActive, prio);
          }
        } else if (args[1] == "del" && args.size() == 3) {
          uint16_t pid = static_cast<uint16_t>(std::stoi(args[2]));
          if (pid == 0 || pid > sw.getNumPorts()) {
            printf("Invalid port number.\n");
          } else {
            node.getLacp().removePortFromLag(pid);
          }
        } else if (args[1] == "max-active" && args.size() == 4) {
          uint16_t lagId = static_cast<uint16_t>(std::stoi(args[2]));
          uint16_t maxAct = static_cast<uint16_t>(std::stoi(args[3]));
          if (lagId == 0) {
            printf("Invalid LAG ID.\n");
          } else {
            node.getLacp().setLagMaxActive(lagId, maxAct);
          }
        } else if (args[1] == "prio" && args.size() == 4) {
          uint16_t pid = static_cast<uint16_t>(std::stoi(args[2]));
          uint16_t prio = static_cast<uint16_t>(std::stoi(args[3]));
          if (pid == 0 || pid > sw.getNumPorts()) {
            printf("Invalid port number.\n");
          } else {
            node.getLacp().setPortPriority(pid, prio);
          }
        } else {
          printf("Usage:\n"
                 "  lag add <lag_id> <port> [active|passive] [priority]\n"
                 "  lag del <port>\n"
                 "  lag max-active <lag_id> <count>\n"
                 "  lag prio <port> <priority>\n");
        }
      } else {
        printf("Unknown command. Type 'help'.\n");
      }
    } catch (const std::exception &e) {
      printf("Error: %s\n", e.what());
    }
  }
}

void runHostCli(HostSocketNode &node) {
  EndHost &host = node.getHost();
  printHostHelp();

  std::string line;
  while (true) {
    printf("%s> ", host.getName().c_str());
    fflush(stdout);

    if (!std::getline(std::cin, line)) {
      break;
    }

    auto args = splitTokens(line);
    if (args.empty()) {
      continue;
    }

    const std::string &cmd = args[0];

    try {
      if (cmd == "quit" || cmd == "exit") {
        break;
      } else if (cmd == "help") {
        printHostHelp();
      } else if (cmd == "info") {
        node.printInfo();
      } else if (cmd == "connect") {
        if (args.size() == 2) {
          uint16_t peerPort = static_cast<uint16_t>(std::stoi(args[1]));
          node.connectTo("127.0.0.1", peerPort);
          printf("Connected to 127.0.0.1:%u\n", peerPort);
        } else if (args.size() == 3) {
          uint16_t peerPort = static_cast<uint16_t>(std::stoi(args[2]));
          node.connectTo(args[1], peerPort);
          printf("Connected to %s:%u\n", args[1].c_str(), peerPort);
        } else {
          printf("Usage: connect [ip] <udp_port>\n");
        }
      } else if (cmd == "disconnect") {
        node.disconnect();
        printf("Disconnected.\n");
      } else if (cmd == "ping" && args.size() >= 2) {
        MACAddress dst{};
        if (!parseMacAddress(args[1], dst)) {
          printf("Invalid MAC format. Example: 02:00:00:00:00:02\n");
          continue;
        }
        uint8_t pcp =
            (args.size() >= 3) ? static_cast<uint8_t>(std::stoi(args[2])) : 0;
        ethFrame_t frame = host.createPingFrame(dst, pcp);
        if (node.sendFrame(frame)) {
          printf("Sent PING_REQ -> %s (pcp=%u)\n", dst.toString().c_str(), pcp);
        }
      } else if (cmd == "send" && args.size() >= 3) {
        MACAddress dst{};
        if (!parseMacAddress(args[1], dst)) {
          printf("Invalid MAC format.\n");
          continue;
        }
        std::string payload;
        for (size_t i = 2; i < args.size(); ++i) {
          if (i > 2)
            payload += " ";
          payload += args[i];
        }
        ethFrame_t frame = host.createFrame(dst, payload);
        if (node.sendFrame(frame)) {
          printf("Sent frame -> %s (%s)\n", dst.toString().c_str(),
                 payload.c_str());
        }
      } else if (cmd == "broadcast" && args.size() >= 2) {
        std::string payload;
        for (size_t i = 1; i < args.size(); ++i) {
          if (i > 1)
            payload += " ";
          payload += args[i];
        }
        MACAddress bcast{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};
        ethFrame_t frame = host.createFrame(bcast, payload);
        if (node.sendFrame(frame)) {
          printf("Sent Broadcast (%s)\n", payload.c_str());
        }
      } else if (cmd == "vlan" && args.size() == 2) {
        if (args[1] == "none") {
          host.setDefaultVlan(std::nullopt);
          printf("Host default VLAN cleared (Untagged).\n");
        } else {
          uint16_t vid = static_cast<uint16_t>(std::stoi(args[1]));
          host.setDefaultVlan(vid);
          printf("Host default VLAN set to %u.\n", vid);
        }
      } else if (cmd == "stats") {
        const auto &c = host.getCounter();
        printf("TX: %" PRIu64 " frames (%" PRIu64 " B) | RX: %" PRIu64
               " frames (%" PRIu64 " B)\n",
               c.txFrames, c.txBytes, c.rxFrames, c.rxBytes);
      } else {
        printf("Unknown command. Type 'help'.\n");
      }
    } catch (const std::exception &e) {
      printf("Error: %s\n", e.what());
    }
  }
}
