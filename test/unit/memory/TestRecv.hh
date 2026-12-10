#include <memory>
#include <vector>

#include "simeng/Port.hh"
#include "simeng/memory/MemPacket.hh"

using simeng::memory::MemPacket;

namespace {

/** A simple class used to recieve responses from memory. */
class testRecv {
 public:
  testRecv() {};

  /** Function used to initialise the Data Port used for bidirection
   * communication. */
  std::shared_ptr<simeng::Port<std::unique_ptr<MemPacket>>> initPort() {
    port_ = std::make_shared<simeng::Port<std::unique_ptr<MemPacket>>>();
    auto fn = [this](std::unique_ptr<MemPacket> packet) -> void {
      this->order.push_back(packet->insnSeqId_);
      this->resp = std::move(packet);
      return;
    };
    port_->registerReceiver(fn);
    return port_;
  }

  /* Holds the most recent response recieved through the port. */
  std::unique_ptr<MemPacket> resp = nullptr;

  /* insnSeqId_ of every response recieved, in arrival order. */
  std::vector<uint64_t> order;

 private:
  /** Data port used for communication with the memory hierarchy. */
  std::shared_ptr<simeng::Port<std::unique_ptr<MemPacket>>> port_ = nullptr;
};

}  // namespace