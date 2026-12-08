#include "simeng/memory/MemPacket.hh"
#include "simeng/memory/SimpleMem.hh"

#include <memory>

#include "gtest/gtest.h"

using simeng::memory::MemPacket;
using simeng::memory::SimpleMem;

namespace {

/** A simple class used to recieve responses from memory. */
class testRecv {
 public:
  testRecv(){};

  /** Function used to initialise the Data Port used for bidirection
   * communication. */
  std::shared_ptr<simeng::Port<std::unique_ptr<MemPacket>>>
  initPort() {
    port_ = std::make_shared<
        simeng::Port<std::unique_ptr<MemPacket>>>();
    auto fn =
        [this](std::unique_ptr<MemPacket> packet) -> void {
      this->resp = std::move(packet);
      return;
    };
    port_->registerReceiver(fn);
    return port_;
  }

  /* Holds the most recent response recieved through the port. */
  std::unique_ptr<MemPacket> resp = nullptr;

 private:
  /** Data port used for communication with the memory hierarchy. */
  std::shared_ptr<simeng::Port<std::unique_ptr<MemPacket>>>
      port_ = nullptr;
};

TEST(SimpleMemTest, Read) {
  SimpleMem sMem = SimpleMem(100);
  testRecv recv = testRecv();
  auto connection =
      simeng::PortMediator<std::unique_ptr<MemPacket>>();
  auto port1 = sMem.initMemPort();
  auto port2 = recv.initPort();
  connection.connect(port1, port2);

  // Test lower bound of memory
  std::vector<char> data = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'};
  uint8_t dataSize = 10;
  uint64_t addr = 0;
  sMem.sendUntimedData(data, addr, dataSize);
  auto req =
      MemPacket::createReadRequest(addr, dataSize, 0, 0, 0);
  req->paddr_ = addr;
  port2->send(std::move(req));

  ASSERT_NE(recv.resp, nullptr);
  EXPECT_TRUE(recv.resp->isResponse());
  EXPECT_TRUE(recv.resp->isRead());
  EXPECT_FALSE(recv.resp->isFaulty());
  EXPECT_EQ(recv.resp->payload(), data);

  // Test upper bound of memory
  data = {'a', 'b', 'c', 'd'};
  addr = 96;
  dataSize = 4;
  sMem.sendUntimedData(data, addr, dataSize);
  auto req2 =
      MemPacket::createReadRequest(addr, dataSize, 1, 0, 0);
  req2->paddr_ = addr;
  port2->send(std::move(req2));
  EXPECT_EQ(recv.resp->payload(), data);
}

TEST(SimpleMemTest, UntimedWrite) {
  SimpleMem sMem = SimpleMem(100);
  std::vector<char> data = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'};
  uint8_t dataSize = 10;
  sMem.sendUntimedData(data, 0, dataSize);
  auto mem = sMem.getUntimedData(0, dataSize);
  EXPECT_EQ(mem, data);
}

TEST(SimpleMemTest, Write) {
  SimpleMem sMem = SimpleMem(100);
  testRecv recv = testRecv();
  auto connection =
      simeng::PortMediator<std::unique_ptr<MemPacket>>();
  auto port1 = sMem.initMemPort();
  auto port2 = recv.initPort();
  connection.connect(port1, port2);

  std::vector<char> data = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'};
  uint8_t dataSize = 10;
  uint64_t addr = 0;
  auto req = MemPacket::createWriteRequest(addr, dataSize, 0, 0,
                                                           0, data);
  req->paddr_ = addr;
  port2->send(std::move(req));

  ASSERT_NE(recv.resp, nullptr);
  EXPECT_TRUE(recv.resp->isResponse());
  EXPECT_TRUE(recv.resp->isWrite());
  EXPECT_FALSE(recv.resp->isFaulty());
  EXPECT_EQ(sMem.getUntimedData(addr, dataSize), data);

  addr = 30;
  auto req2 = MemPacket::createWriteRequest(addr, dataSize, 1,
                                                            0, 0, data);
  req2->paddr_ = addr;
  port2->send(std::move(req2));

  ASSERT_NE(recv.resp, nullptr);
  EXPECT_TRUE(recv.resp->isResponse());
  EXPECT_TRUE(recv.resp->isWrite());
  EXPECT_FALSE(recv.resp->isFaulty());
  EXPECT_EQ(sMem.getUntimedData(addr, dataSize), data);

  addr = 90;
  auto req3 = MemPacket::createWriteRequest(addr, dataSize, 1,
                                                            0, 0, data);
  req3->paddr_ = addr;
  port2->send(std::move(req3));

  ASSERT_NE(recv.resp, nullptr);
  EXPECT_TRUE(recv.resp->isResponse());
  EXPECT_TRUE(recv.resp->isWrite());
  EXPECT_FALSE(recv.resp->isFaulty());
  EXPECT_EQ(sMem.getUntimedData(addr, dataSize), data);
}

TEST(SimpleMemTest, StartsZeroed) {
  SimpleMem sMem = SimpleMem(100);
  EXPECT_EQ(sMem.getMemorySize(), 100);
  EXPECT_EQ(sMem.getUntimedData(0, 100), std::vector<char>(100, 0));
}

TEST(SimpleMemTest, IgnoredReadReturnsZero) {
  SimpleMem sMem = SimpleMem(100);
  testRecv recv = testRecv();
  auto connection =
      simeng::PortMediator<std::unique_ptr<MemPacket>>();
  auto port1 = sMem.initMemPort();
  auto port2 = recv.initPort();
  connection.connect(port1, port2);

  std::vector<char> data = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'};
  uint8_t dataSize = 10;
  uint64_t addr = 0;
  sMem.sendUntimedData(data, addr, dataSize);
  auto req =
      MemPacket::createReadRequest(addr, dataSize, 0, 0, 0);
  req->paddr_ = addr;
  req->markAsIgnored();
  port2->send(std::move(req));

  ASSERT_NE(recv.resp, nullptr);
  EXPECT_TRUE(recv.resp->isResponse());
  EXPECT_EQ(recv.resp->payload(), std::vector<char>(dataSize, 0));
}

};  // namespace
