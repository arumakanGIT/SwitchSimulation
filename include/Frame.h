#ifndef FRAME_H
#define FRAME_H

#include <cstdint>
#include <linux/if_ether.h>
#include <optional>
#include <string>

#include "Logger.hpp"
#include "Types.h"

class Frame {
public:
  Frame(MACAddress src, MACAddress dst, uint16_t ethertype, std::string payload)
      : frame{src,
              dst,
              ethertype,
              ControlProtocol::NONE,
              std::nullopt,
              0,
              64,
              payload,
              0,
              0,
              0} {
    LOG_PRINT(
        "frame created: src=" + src.toString() + ", dst=" + dst.toString() +
        ", ethertype=" + std::to_string(ethertype) + ", payload=" + payload);
  };

  void setFrame(const ethFrame_t &frame) { this->frame = frame; }
  ethFrame_t getFrame() const { return frame; }

private:
  ethFrame_t frame;
};

#endif // FRAME_H