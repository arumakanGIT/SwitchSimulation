#ifndef FRAME_H
#define FRAME_H

#include <string>
#include <linux/if_ether.h>

class Frame {
private:
  std::string data;
  

public:
  Frame(const std::string &d) : data(d) {}
  const std::string &getData() const { return data; }
  void setData(const std::string &d) { data = d; }
};

#endif // FRAME_H