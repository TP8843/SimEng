#include <memory>
#include <vector>

#include "./TestRecv.hh"

#include "gtest/gtest.h"
#include "simeng/Port.hh"
#include "simeng/memory/MemPacket.hh"
#include "simeng/memory/SimpleMem.hh"

using simeng::memory::MemPacket;
using simeng::memory::SimpleMem;

namespace {

class SimpleMemTest : public ::testing::Test {
 protected:
  SimpleMem sMem_ = SimpleMem(100);
  testRecv recv_ = testRecv();

  std::shared_ptr<simeng::Port<std::unique_ptr<MemPacket>>> memPort_ = sMem_.initMemPort();
  std::shared_ptr<simeng::Port<std::unique_ptr<MemPacket>>> sysPort_ = sMem_.initSystemPort();
};

TEST_F(SimpleMemTest, Read) {
  // Test lower bound of memory
  std::vector<char> data = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'};
  size_t dataSize = 10;
  uint64_t addr = 0;
  sMem_.sendUntimedData(data, addr, dataSize);
  auto req = MemPacket::createReadRequest(addr, dataSize, 0, 0, 0);
  req->paddr_ = addr;
  sysPort_->send(std::move(req));

  ASSERT_NE(recv_.resp, nullptr);
  EXPECT_TRUE(recv_.resp->isResponse());
  EXPECT_TRUE(recv_.resp->isRead());
  EXPECT_FALSE(recv_.resp->isFaulty());
  EXPECT_EQ(recv_.resp->payload(), data);

  // Test upper bound of memory
  recv_.resp = nullptr;
  data = {'9', '8', '7', '6', '5', '4', '3', '2', '1', '0'};
  addr = 90;
  dataSize = 10;
  sMem_.sendUntimedData(data, addr, dataSize);
  auto req2 = MemPacket::createReadRequest(addr, dataSize, 1, 0, 0);
  req2->paddr_ = addr;
  sysPort_->send(std::move(req2));
  ASSERT_NE(recv_.resp, nullptr);
  EXPECT_TRUE(recv_.resp->isResponse());
  EXPECT_TRUE(recv_.resp->isRead());
  EXPECT_FALSE(recv_.resp->isFaulty());
  EXPECT_EQ(recv_.resp->payload(), data);
}

TEST_F(SimpleMemTest, UntimedWrite) {
  SimpleMem sMem = SimpleMem(100);
  std::vector<char> data = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'};
  size_t dataSize = 10;
  sMem_.sendUntimedData(data, 0, dataSize);
  auto mem = sMem_.getUntimedData(0, dataSize);
  EXPECT_EQ(mem, data);
}

TEST_F(SimpleMemTest, Write) {
  std::vector<char> data = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'};
  size_t dataSize = 10;
  uint64_t addr = 0;
  auto req = MemPacket::createWriteRequest(addr, dataSize, 0, 0, 0, data);
  req->paddr_ = addr;
  sysPort_->send(std::move(req));

  ASSERT_NE(recv_.resp, nullptr);
  EXPECT_TRUE(recv_.resp->isResponse());
  EXPECT_TRUE(recv_.resp->isWrite());
  EXPECT_FALSE(recv_.resp->isFaulty());
  EXPECT_EQ(sMem_.getUntimedData(addr, dataSize), data);

  addr = 30;
  recv_.resp = nullptr;
  auto req2 = MemPacket::createWriteRequest(addr, dataSize, 1, 0, 0, data);
  req2->paddr_ = addr;
  sysPort_->send(std::move(req2));

  ASSERT_NE(recv_.resp, nullptr);
  EXPECT_TRUE(recv_.resp->isResponse());
  EXPECT_TRUE(recv_.resp->isWrite());
  EXPECT_FALSE(recv_.resp->isFaulty());
  EXPECT_EQ(sMem_.getUntimedData(addr, dataSize), data);

  addr = 90;
  recv_.resp = nullptr;
  auto req3 = MemPacket::createWriteRequest(addr, dataSize, 1, 0, 0, data);
  req3->paddr_ = addr;
  sysPort_->send(std::move(req3));

  ASSERT_NE(recv_.resp, nullptr);
  EXPECT_TRUE(recv_.resp->isResponse());
  EXPECT_TRUE(recv_.resp->isWrite());
  EXPECT_FALSE(recv_.resp->isFaulty());
  EXPECT_EQ(sMem_.getUntimedData(addr, dataSize), data);
}

TEST_F(SimpleMemTest, StartsZeroed) {
  SimpleMem sMem = SimpleMem(100);
  EXPECT_EQ(sMem_.getMemorySize(), 100);
  EXPECT_EQ(sMem_.getUntimedData(0, 100), std::vector<char>(100, 0));
}

TEST_F(SimpleMemTest, IgnoredReadReturnsZero) {
  SimpleMem sMem = SimpleMem(100);
  testRecv recv = testRecv();
  auto connection = simeng::PortMediator<std::unique_ptr<MemPacket>>();
  auto memPort_ = sMem_.initMemPort();
  auto sysPort_ = recv_.initPort();
  connection.connect(memPort_, sysPort_);

  std::vector<char> data = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'};
  size_t dataSize = 10;
  uint64_t addr = 0;
  sMem_.sendUntimedData(data, addr, dataSize);
  auto req = MemPacket::createReadRequest(addr, dataSize, 0, 0, 0);
  req->paddr_ = addr;
  req->markAsIgnored();
  sysPort_->send(std::move(req));

  ASSERT_NE(recv_.resp, nullptr);
  EXPECT_TRUE(recv_.resp->isResponse());
  EXPECT_EQ(recv_.resp->payload(), std::vector<char>(dataSize, 0));
}

TEST_F(SimpleMemTest, IgnoredWriteLeavesMemoryUnchanged) {
  SimpleMem sMem = SimpleMem(100);
  testRecv recv = testRecv();
  auto connection = simeng::PortMediator<std::unique_ptr<MemPacket>>();
  auto memPort_ = sMem_.initMemPort();
  auto sysPort_ = recv_.initPort();
  connection.connect(memPort_, sysPort_);

  std::vector<char> data = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'};
  size_t dataSize = 10;
  uint64_t addr = 0;
  sMem_.sendUntimedData(data, addr, dataSize);
  auto req = MemPacket::createWriteRequest(
      addr, dataSize, 0, 0, 0,
      {'9', '8', '7', '6', '5', '4', '3', '2', '1', '0'});
  req->paddr_ = addr;
  req->markAsIgnored();
  sysPort_->send(std::move(req));

  ASSERT_NE(recv_.resp, nullptr);
  EXPECT_TRUE(recv_.resp->isResponse());
  EXPECT_EQ(sMem_.getUntimedData(addr, dataSize), data);
}

TEST_F(SimpleMemTest, ResponseSentAsRequestIsFaulty) {
  SimpleMem sMem = SimpleMem(100);
  testRecv recv = testRecv();
  auto connection = simeng::PortMediator<std::unique_ptr<MemPacket>>();
  auto memPort_ = sMem_.initMemPort();
  auto sysPort_ = recv_.initPort();
  connection.connect(memPort_, sysPort_);

  std::vector<char> data = {'1', '2', '3', '4'};
  size_t dataSize = 4;
  uint64_t addr = 0;
  auto req = MemPacket::createReadRequest(addr, dataSize, 0, 0, 0);
  req->paddr_ = addr;
  req->turnIntoReadResponse(data);

  testing::internal::CaptureStderr();
  sysPort_->send(std::move(req));
  std::string str = testing::internal::GetCapturedStderr();
  EXPECT_EQ(str,
            "[SimEng:SimpleMem] Invalid MemPacket type for requesting access "
            "to memory. Requests to memory should either be of type "
            "READ_REQUEST or WRITE_REQUEST.\n");

  ASSERT_NE(recv_.resp, nullptr);
  EXPECT_TRUE(recv_.resp->isFaulty());
}

TEST_F(SimpleMemTest, SystemPort) {
  SimpleMem sMem = SimpleMem(100);
  testRecv recv = testRecv();
  auto connection = simeng::PortMediator<std::unique_ptr<MemPacket>>();
  auto memPort_ = sMem_.initSystemPort();
  auto sysPort_ = recv_.initPort();
  connection.connect(memPort_, sysPort_);

  std::vector<char> data = {'1', '2'};
  size_t dataSize = 2;
  uint64_t addr = 10;
  auto write = MemPacket::createWriteRequest(addr, dataSize, 0, 0, 0, data);
  write->paddr_ = 10;
  sysPort_->send(std::move(write));
  ASSERT_NE(recv_.resp, nullptr);
  EXPECT_TRUE(recv_.resp->isWrite());

  recv_.resp = nullptr;
  auto read = MemPacket::createReadRequest(addr, dataSize, 0, 0, 0);
  read->paddr_ = 10;
  sysPort_->send(std::move(read));
  ASSERT_NE(recv_.resp, nullptr);
  EXPECT_TRUE(recv_.resp->isRead());
  EXPECT_EQ(recv_.resp->payload(), data);
}

}  // namespace
