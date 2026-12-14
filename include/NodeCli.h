#ifndef NODE_CLI_H
#define NODE_CLI_H

#include "SocketNode.h"
#include "Types.h"
#include <string>

bool parseMacAddress(const std::string &str, MACAddress &out);

void runSwitchCli(SwitchSocketNode &node);
void runHostCli(HostSocketNode &node);

#endif // NODE_CLI_H
