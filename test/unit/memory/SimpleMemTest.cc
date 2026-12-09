#include <memory>
#include <vector>

#include "gtest/gtest.h"
#include "simeng/memory/MemPacket.hh"
#include "simeng/memory/SimpleMem.hh"

using simeng::memory::MemPacket;
using simeng::memory::SimpleMem;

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
  std::shared_ptr<simeng::Port<std::unique_ptr<MemPacket>>> port_ = nullptr;
};

TEST(SimpleMemTest, Read) {
  SimpleMem sMem = SimpleMem(100);
  testRecv recv = testRecv();
  auto connection = simeng::PortMediator<std::unique_ptr<MemPacket>>();
  auto port1 = sMem.initMemPort();
  auto port2 = recv.initPort();
  connection.connect(port1, port2);

  // Test lower bound of memory
  std::vector<char> data = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'};
  size_t dataSize = 10;
  uint64_t addr = 0;
  sMem.sendUntimedData(data, addr, dataSize);
  auto req = MemPacket::createReadRequest(addr, dataSize, 0, 0, 0);
  req->paddr_ = addr;
  port2->send(std::move(req));

  ASSERT_NE(recv.resp, nullptr);
  EXPECT_TRUE(recv.resp->isResponse());
  EXPECT_TRUE(recv.resp->isRead());
  EXPECT_FALSE(recv.resp->isFaulty());
  EXPECT_EQ(recv.resp->payload(), data);

  // Test upper bound of memory
  recv.resp = nullptr;
  data = {'9', '8', '7', '6', '5', '4', '3', '2', '1', '0'};
  addr = 90;
  dataSize = 10;
  sMem.sendUntimedData(data, addr, dataSize);
  auto req2 = MemPacket::createReadRequest(addr, dataSize, 1, 0, 0);
  req2->paddr_ = addr;
  port2->send(std::move(req2));
  ASSERT_NE(recv.resp, nullptr);
  EXPECT_TRUE(recv.resp->isResponse());
  EXPECT_TRUE(recv.resp->isRead());
  EXPECT_FALSE(recv.resp->isFaulty());
  EXPECT_EQ(recv.resp->payload(), data);
}

TEST(SimpleMemTest, UntimedWrite) {
  SimpleMem sMem = SimpleMem(100);
  std::vector<char> data = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'};
  size_t dataSize = 10;
  sMem.sendUntimedData(data, 0, dataSize);
  auto mem = sMem.getUntimedData(0, dataSize);
  EXPECT_EQ(mem, data);
}

TEST(SimpleMemTest, Write) {
  SimpleMem sMem = SimpleMem(100);
  testRecv recv = testRecv();
  auto connection = simeng::PortMediator<std::unique_ptr<MemPacket>>();
  auto port1 = sMem.initMemPort();
  auto port2 = recv.initPort();
  connection.connect(port1, port2);

  std::vector<char> data = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'};
  size_t dataSize = 10;
  uint64_t addr = 0;
  auto req = MemPacket::createWriteRequest(addr, dataSize, 0, 0, 0, data);
  req->paddr_ = addr;
  port2->send(std::move(req));

  ASSERT_NE(recv.resp, nullptr);
  EXPECT_TRUE(recv.resp->isResponse());
  EXPECT_TRUE(recv.resp->isWrite());
  EXPECT_FALSE(recv.resp->isFaulty());
  EXPECT_EQ(sMem.getUntimedData(addr, dataSize), data);

  addr = 30;
  recv.resp = nullptr;
  auto req2 = MemPacket::createWriteRequest(addr, dataSize, 1, 0, 0, data);
  req2->paddr_ = addr;
  port2->send(std::move(req2));

  ASSERT_NE(recv.resp, nullptr);
  EXPECT_TRUE(recv.resp->isResponse());
  EXPECT_TRUE(recv.resp->isWrite());
  EXPECT_FALSE(recv.resp->isFaulty());
  EXPECT_EQ(sMem.getUntimedData(addr, dataSize), data);

  addr = 90;
  recv.resp = nullptr;
  auto req3 = MemPacket::createWriteRequest(addr, dataSize, 1, 0, 0, data);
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
  auto connection = simeng::PortMediator<std::unique_ptr<MemPacket>>();
  auto port1 = sMem.initMemPort();
  auto port2 = recv.initPort();
  connection.connect(port1, port2);

  std::vector<char> data = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'};
  size_t dataSize = 10;
  uint64_t addr = 0;
  sMem.sendUntimedData(data, addr, dataSize);
  auto req = MemPacket::createReadRequest(addr, dataSize, 0, 0, 0);
  req->paddr_ = addr;
  req->markAsIgnored();
  port2->send(std::move(req));

  ASSERT_NE(recv.resp, nullptr);
  EXPECT_TRUE(recv.resp->isResponse());
  EXPECT_EQ(recv.resp->payload(), std::vector<char>(dataSize, 0));
}

TEST(SimpleMemTest, IgnoredWriteLeavesMemoryUnchanged) {
  SimpleMem sMem = SimpleMem(100);
  testRecv recv = testRecv();
  auto connection = simeng::PortMediator<std::unique_ptr<MemPacket>>();
  auto port1 = sMem.initMemPort();
  auto port2 = recv.initPort();
  connection.connect(port1, port2);

  std::vector<char> data = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'};
  size_t dataSize = 10;
  uint64_t addr = 0;
  sMem.sendUntimedData(data, addr, dataSize);
  auto req = MemPacket::createWriteRequest(
      addr, dataSize, 0, 0, 0,
      {'9', '8', '7', '6', '5', '4', '3', '2', '1', '0'});
  req->paddr_ = addr;
  req->markAsIgnored();
  port2->send(std::move(req));

  ASSERT_NE(recv.resp, nullptr);
  EXPECT_TRUE(recv.resp->isResponse());
  EXPECT_EQ(sMem.getUntimedData(addr, dataSize), data);
}

TEST(SimpleMemTest, ResponseSentAsRequestIsFaulty) {
  SimpleMem sMem = SimpleMem(100);
  testRecv recv = testRecv();
  auto connection = simeng::PortMediator<std::unique_ptr<MemPacket>>();
  auto port1 = sMem.initMemPort();
  auto port2 = recv.initPort();
  connection.connect(port1, port2);

  std::vector<char> data = {'1', '2', '3', '4'};
  size_t dataSize = 4;
  uint64_t addr = 0;
  auto req = MemPacket::createReadRequest(addr, dataSize, 0, 0, 0);
  req->paddr_ = addr;
  req->turnIntoReadResponse(data);

  testing::internal::CaptureStderr();
  port2->send(std::move(req));
  std::string str = testing::internal::GetCapturedStderr();
  EXPECT_EQ(str,
            "[SimEng:SimpleMem] Invalid MemPacket type for requesting access "
            "to memory. Requests to memory should either be of type "
            "READ_REQUEST or WRITE_REQUEST.\n");

  ASSERT_NE(recv.resp, nullptr);
  EXPECT_TRUE(recv.resp->isFaulty());
}

TEST(SimpleMemTest, SystemPort) {
  SimpleMem sMem = SimpleMem(100);
  testRecv recv = testRecv();
  auto connection = simeng::PortMediator<std::unique_ptr<MemPacket>>();
  auto port1 = sMem.initSystemPort();
  auto port2 = recv.initPort();
  connection.connect(port1, port2);

  std::vector<char> data = {'1', '2'};
  size_t dataSize = 2;
  uint64_t addr = 10;
  auto write = MemPacket::createWriteRequest(addr, dataSize, 0, 0, 0, data);
  write->paddr_ = 10;
  port2->send(std::move(write));
  ASSERT_NE(recv.resp, nullptr);
  EXPECT_TRUE(recv.resp->isWrite());

  recv.resp = nullptr;
  auto read = MemPacket::createReadRequest(addr, dataSize, 0, 0, 0);
  read->paddr_ = 10;
  port2->send(std::move(read));
  ASSERT_NE(recv.resp, nullptr);
  EXPECT_TRUE(recv.resp->isRead());
  EXPECT_EQ(recv.resp->payload(), data);
}

}  // namespace
