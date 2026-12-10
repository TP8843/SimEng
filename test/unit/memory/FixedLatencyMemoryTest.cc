#include <memory>
#include <vector>

#include "./TestRecv.hh"
#include "gtest/gtest.h"
#include "simeng/Port.hh"
#include "simeng/memory/FixedLatencyMemory.hh"
#include "simeng/memory/MemPacket.hh"

using simeng::memory::FixedLatencyMemory;

namespace {

class FixedLatencyMemoryTest : public ::testing::Test {
 protected:
  void createMem(uint16_t latency) {
    memory_ = std::make_unique<FixedLatencyMemory>(100, latency);
    memPort_ = memory_->initMemPort();
    sysPort_ = memory_->initSystemPort();
  }

  std::unique_ptr<FixedLatencyMemory> memory_;

  testRecv recv_ = testRecv();

  simeng::PortMediator<std::unique_ptr<MemPacket>> connection_;

  std::shared_ptr<simeng::Port<std::unique_ptr<MemPacket>>> memPort_;
  std::shared_ptr<simeng::Port<std::unique_ptr<MemPacket>>> sysPort_;
  std::shared_ptr<simeng::Port<std::unique_ptr<MemPacket>>> testPort_ =
      recv_.initPort();
};

TEST_F(FixedLatencyMemoryTest, ReadCompletesAfterLatency) {
  createMem(2);
  connection_.connect(memPort_, testPort_);

  // Send test data
  std::vector<char> data = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'};
  size_t dataSize = 10;
  uint64_t addr = 0;
  memory_->sendUntimedData(data, addr, dataSize);

  auto req = MemPacket::createReadRequest(addr, dataSize, 0, 0, 0);
  req->paddr_ = 0;
  testPort_->send(std::move(req));

  // Response should be initially nullptr
  EXPECT_EQ(recv_.resp, nullptr);

  memory_->tick();
  EXPECT_EQ(recv_.resp, nullptr);

  memory_->tick();
  ASSERT_NE(recv_.resp, nullptr);

  EXPECT_TRUE(recv_.resp->isResponse());
  EXPECT_TRUE(recv_.resp->isRead());
  EXPECT_FALSE(recv_.resp->isFaulty());
  EXPECT_EQ(recv_.resp->payload(), data);
}

TEST_F(FixedLatencyMemoryTest, WriteCompletesAfterLatency) {
  createMem(2);
  connection_.connect(memPort_, testPort_);

  // Send test data
  std::vector<char> data = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'};
  size_t dataSize = 10;
  uint64_t addr = 0;

  auto req = MemPacket::createWriteRequest(addr, dataSize, 0, 0, 0, data);
  req->paddr_ = 0;
  testPort_->send(std::move(req));

  // Response should be initially nullptr
  EXPECT_EQ(recv_.resp, nullptr);

  memory_->tick();
  EXPECT_EQ(recv_.resp, nullptr);

  memory_->tick();
  ASSERT_NE(recv_.resp, nullptr);

  EXPECT_TRUE(recv_.resp->isResponse());
  EXPECT_TRUE(recv_.resp->isWrite());
  EXPECT_FALSE(recv_.resp->isFaulty());
  EXPECT_EQ(recv_.resp->payload(), memory_->getUntimedData(addr, dataSize));
}

TEST_F(FixedLatencyMemoryTest, ZeroLatency) {
  createMem(0);
  connection_.connect(memPort_, testPort_);

  // Send test data
  std::vector<char> data = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'};
  size_t dataSize = 10;
  uint64_t addr = 0;

  auto req = MemPacket::createWriteRequest(addr, dataSize, 0, 0, 0, data);
  req->paddr_ = 0;
  testPort_->send(std::move(req));

  // Response should be initially nullptr
  EXPECT_EQ(recv_.resp, nullptr);

  memory_->tick();
  ASSERT_NE(recv_.resp, nullptr);

  EXPECT_TRUE(recv_.resp->isResponse());
  EXPECT_TRUE(recv_.resp->isWrite());
  EXPECT_FALSE(recv_.resp->isFaulty());
  EXPECT_EQ(recv_.resp->payload(), memory_->getUntimedData(addr, dataSize));
}

TEST_F(FixedLatencyMemoryTest, RequestsCompleteInOrder) {
  createMem(2);
  connection_.connect(memPort_, testPort_);

  // Send test data
  std::vector<char> data = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'};
  size_t dataSize = 10;
  uint64_t addr = 0;

  auto req1 = MemPacket::createWriteRequest(addr, dataSize, 0, 0, 0, data);
  req1->paddr_ = 0;
  testPort_->send(std::move(req1));

  // Response should be initially nullptr
  EXPECT_EQ(recv_.resp, nullptr);

  memory_->tick();
  EXPECT_EQ(recv_.resp, nullptr);

  auto req2 = MemPacket::createReadRequest(addr, dataSize, 1, 0, 0);
  req2->paddr_ = 0;
  testPort_->send(std::move(req2));

  memory_->tick();
  ASSERT_NE(recv_.resp, nullptr);

  EXPECT_TRUE(recv_.resp->isResponse());
  EXPECT_TRUE(recv_.resp->isWrite());
  EXPECT_FALSE(recv_.resp->isFaulty());
  EXPECT_EQ(recv_.resp->payload(), memory_->getUntimedData(addr, dataSize));

  recv_.resp = nullptr;

  memory_->tick();
  ASSERT_NE(recv_.resp, nullptr);

  EXPECT_TRUE(recv_.resp->isResponse());
  EXPECT_TRUE(recv_.resp->isRead());
  EXPECT_FALSE(recv_.resp->isFaulty());
  EXPECT_EQ(recv_.resp->payload(), data);

  EXPECT_EQ(recv_.order, (std::vector<uint64_t>{0, 1}));
}

TEST_F(FixedLatencyMemoryTest, UntimedRequestIsImmediate) {
  createMem(2);
  connection_.connect(memPort_, testPort_);

  // Send test data
  std::vector<char> data = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9'};
  size_t dataSize = 10;
  uint64_t addr = 0;

  auto req = MemPacket::createWriteRequest(addr, dataSize, 0, 0, 0, data);
  req->paddr_ = 0;
  req->markAsUntimed();
  testPort_->send(std::move(req));

  ASSERT_NE(recv_.resp, nullptr);
  EXPECT_TRUE(recv_.resp->isResponse());
  EXPECT_TRUE(recv_.resp->isWrite());
  EXPECT_TRUE(recv_.resp->isUntimed());
  EXPECT_FALSE(recv_.resp->isFaulty());
  EXPECT_EQ(memory_->getUntimedData(addr, dataSize), data);

  recv_.resp = nullptr;

  req = MemPacket::createReadRequest(addr, dataSize, 0, 0, 0);
  req->paddr_ = 0;
  req->markAsUntimed();
  testPort_->send(std::move(req));

  ASSERT_NE(recv_.resp, nullptr);
  EXPECT_TRUE(recv_.resp->isResponse());
  EXPECT_TRUE(recv_.resp->isRead());
  EXPECT_TRUE(recv_.resp->isUntimed());
  EXPECT_FALSE(recv_.resp->isFaulty());
  EXPECT_EQ(recv_.resp->payload(), data);
}

TEST_F(FixedLatencyMemoryTest, UntimedWriteFlushesOverlappingQueuedWrite) {
  createMem(2);
  connection_.connect(memPort_, testPort_);

  // Send test data
  std::vector<char> data1 = std::vector<char>(10, '0');
  std::vector<char> data2 = std::vector<char>(10, 'a');
  std::vector<char> expected = std::vector<char>(5, '0');
  expected.insert(expected.end(), 10, 'a');

  auto req1 = MemPacket::createWriteRequest(0, data1.size(), 1, 0, 0, data1);
  req1->paddr_ = 0;
  testPort_->send(std::move(req1));

  auto req2 = MemPacket::createWriteRequest(5, data2.size(), 2, 0, 0, data2);
  req2->paddr_ = 5;
  req2->markAsUntimed();
  testPort_->send(std::move(req2));

  // Queued request should be flushed by untimed write
  ASSERT_NE(recv_.resp, nullptr);
  EXPECT_TRUE(recv_.resp->isResponse());
  EXPECT_TRUE(recv_.resp->isWrite());
  EXPECT_TRUE(recv_.resp->isUntimed());
  EXPECT_FALSE(recv_.resp->isFaulty());
  EXPECT_EQ(memory_->getUntimedData(0, 15), expected);

  EXPECT_EQ(recv_.order, (std::vector<uint64_t>{1, 2}));

  recv_.resp = nullptr;

  memory_->tick();
  memory_->tick();

  // The initial timed write should have been removed from the queue
  EXPECT_EQ(recv_.order.size(), 2);
  EXPECT_EQ(memory_->getUntimedData(0, 15), expected);
}

TEST_F(FixedLatencyMemoryTest, UntimedWriteUsesPhysicalAddress) {
  createMem(2);
  connection_.connect(memPort_, testPort_);

  // Send test data
  std::vector<char> data1 = std::vector<char>(10, '0');
  std::vector<char> data2 = std::vector<char>(10, 'a');
  std::vector<char> expected = std::vector<char>(5, '0');
  expected.insert(expected.end(), 10, 'a');

  auto req1 = MemPacket::createWriteRequest(0, data1.size(), 1, 0, 0, data1);
  req1->paddr_ = 0;
  testPort_->send(std::move(req1));

  auto req2 = MemPacket::createWriteRequest(20, data2.size(), 2, 0, 0, data2);
  req2->paddr_ = 5;
  req2->markAsUntimed();
  testPort_->send(std::move(req2));

  // Queued request should be flushed by untimed write
  ASSERT_NE(recv_.resp, nullptr);
  EXPECT_TRUE(recv_.resp->isResponse());
  EXPECT_TRUE(recv_.resp->isWrite());
  EXPECT_TRUE(recv_.resp->isUntimed());
  EXPECT_FALSE(recv_.resp->isFaulty());
  EXPECT_EQ(memory_->getUntimedData(0, 15), expected);

  EXPECT_EQ(recv_.order, (std::vector<uint64_t>{1, 2}));

  recv_.resp = nullptr;

  memory_->tick();
  memory_->tick();

  // The initial timed write should have been removed from the queue
  EXPECT_EQ(recv_.order.size(), 2);
  EXPECT_EQ(memory_->getUntimedData(0, 15), expected);
}

TEST_F(FixedLatencyMemoryTest, UntimedWriteAboveLeavesNonOverlappingQueued) {
  createMem(2);
  connection_.connect(memPort_, testPort_);

  // Prefill memory to make errors easier to see
  memory_->sendUntimedData(std::vector<char>(50, 'X'), 0, 50);

  // Send test data
  std::vector<char> data1 = std::vector<char>(10, '0');
  std::vector<char> data2 = std::vector<char>(10, 'a');
  std::vector<char> expected = std::vector<char>(20, 'X');
  expected.insert(expected.end(), 10, 'a');

  auto req1 = MemPacket::createWriteRequest(0, data1.size(), 1, 0, 0, data1);
  req1->paddr_ = 0;
  testPort_->send(std::move(req1));

  auto req2 = MemPacket::createWriteRequest(20, data2.size(), 2, 0, 0, data2);
  req2->paddr_ = 20;
  req2->markAsUntimed();
  testPort_->send(std::move(req2));

  // Queued request should not be flushed by untimed write
  ASSERT_NE(recv_.resp, nullptr);
  EXPECT_TRUE(recv_.resp->isResponse());
  EXPECT_TRUE(recv_.resp->isWrite());
  EXPECT_TRUE(recv_.resp->isUntimed());
  EXPECT_FALSE(recv_.resp->isFaulty());
  EXPECT_EQ(memory_->getUntimedData(0, 30), expected);

  EXPECT_EQ(recv_.order, (std::vector<uint64_t>{2}));

  recv_.resp = nullptr;

  memory_->tick();
  memory_->tick();

  expected = std::vector<char>(10, '0');
  expected.insert(expected.end(), 10, 'X');
  expected.insert(expected.end(), 10, 'a');

  // The initial timed write should now have committed in the correct order
  EXPECT_EQ(recv_.order.size(), 2);
  EXPECT_EQ(recv_.order, (std::vector<uint64_t>{2, 1}));
  EXPECT_EQ(memory_->getUntimedData(0, 30), expected);
}

TEST_F(FixedLatencyMemoryTest, UntimedWriteBelowLeavesNonOverlappingQueued) {
  createMem(2);
  connection_.connect(memPort_, testPort_);

  // Prefill memory to make errors easier to see
  memory_->sendUntimedData(std::vector<char>(50, 'X'), 0, 50);

  // Send test data
  std::vector<char> data1 = std::vector<char>(10, '0');
  std::vector<char> data2 = std::vector<char>(10, 'a');
  std::vector<char> expected = std::vector<char>(10, 'a');
  expected.insert(expected.end(), 20, 'X');

  auto req1 = MemPacket::createWriteRequest(20, data1.size(), 1, 0, 0, data1);
  req1->paddr_ = 20;
  testPort_->send(std::move(req1));

  auto req2 = MemPacket::createWriteRequest(0, data2.size(), 2, 0, 0, data2);
  req2->paddr_ = 0;
  req2->markAsUntimed();
  testPort_->send(std::move(req2));

  // Queued request should not be flushed by untimed write
  ASSERT_NE(recv_.resp, nullptr);
  EXPECT_TRUE(recv_.resp->isResponse());
  EXPECT_TRUE(recv_.resp->isWrite());
  EXPECT_TRUE(recv_.resp->isUntimed());
  EXPECT_FALSE(recv_.resp->isFaulty());
  EXPECT_EQ(memory_->getUntimedData(0, 30), expected);

  EXPECT_EQ(recv_.order, (std::vector<uint64_t>{2}));

  recv_.resp = nullptr;

  memory_->tick();
  memory_->tick();

  expected = std::vector<char>(10, 'a');
  expected.insert(expected.end(), 10, 'X');
  expected.insert(expected.end(), 10, '0');

  // The initial timed write should now have committed in the correct order
  EXPECT_EQ(recv_.order.size(), 2);
  EXPECT_EQ(recv_.order, (std::vector<uint64_t>{2, 1}));
  EXPECT_EQ(memory_->getUntimedData(0, 30), expected);
}

TEST_F(FixedLatencyMemoryTest, UntimedData) {
  createMem(2);
  connection_.connect(memPort_, testPort_);

  EXPECT_EQ(memory_->getMemorySize(), 100u);

  std::vector<char> data1 = std::vector<char>(10, '0');
  std::vector<char> data2 = std::vector<char>(10, '1');
  std::vector<char> data3 = std::vector<char>(10, '2');

  memory_->sendUntimedData(data1, 0, 10);
  memory_->sendUntimedData(data2, 50, 10);
  memory_->sendUntimedData(data3, 90, 10);

  EXPECT_EQ(memory_->getUntimedData(0, 10), data1);
  EXPECT_EQ(memory_->getUntimedData(50, 10), data2);
  EXPECT_EQ(memory_->getUntimedData(90, 10), data3);
}

TEST_F(FixedLatencyMemoryTest, IgnoredReadRequest) {
  createMem(2);
  connection_.connect(memPort_, testPort_);

  memory_->sendUntimedData(std::vector(50, 'X'), 0, 50);

  auto req = MemPacket::createReadRequest(0, 10, 1, 0, 0);
  req->paddr_ = 0;
  req->markAsIgnored();
  testPort_->send(std::move(req));

  // Should receive immediate response with 0s
  ASSERT_NE(recv_.resp, nullptr);
  EXPECT_TRUE(recv_.resp->isResponse());
  EXPECT_TRUE(recv_.resp->isRead());
  EXPECT_TRUE(recv_.resp->ignore());
  EXPECT_FALSE(recv_.resp->isFaulty());
  EXPECT_EQ(recv_.resp->payload(), std::vector<char>(10, '\0'));
}

TEST_F(FixedLatencyMemoryTest, IgnoredWriteRequest) {
  createMem(2);
  connection_.connect(memPort_, testPort_);

  memory_->sendUntimedData(std::vector(50, 'X'), 0, 50);

  auto req =
      MemPacket::createWriteRequest(0, 10, 1, 0, 0, std::vector<char>(10, 'a'));
  req->paddr_ = 0;
  req->markAsIgnored();
  testPort_->send(std::move(req));

  // Should receive immediate response with no update to memory
  ASSERT_NE(recv_.resp, nullptr);
  EXPECT_TRUE(recv_.resp->isResponse());
  EXPECT_TRUE(recv_.resp->isWrite());
  EXPECT_TRUE(recv_.resp->ignore());
  EXPECT_FALSE(recv_.resp->isFaulty());
  EXPECT_EQ(memory_->getUntimedData(0, 10), std::vector<char>(10, 'X'));
}

TEST_F(FixedLatencyMemoryTest, SystemPort) {
  createMem(2);
  connection_.connect(sysPort_, testPort_);

  std::vector<char> data(10, 'a');

  auto req1 = MemPacket::createWriteRequest(0, 10, 1, 0, 0, data);
  req1->paddr_ = 0;
  testPort_->send(std::move(req1));

  // Should receive immediate response
  ASSERT_NE(recv_.resp, nullptr);
  EXPECT_TRUE(recv_.resp->isResponse());
  EXPECT_TRUE(recv_.resp->isWrite());
  EXPECT_FALSE(recv_.resp->isFaulty());
  EXPECT_EQ(memory_->getUntimedData(0, 10), data);

  recv_.resp = nullptr;

  auto req2 = MemPacket::createReadRequest(0, 10, 2, 0, 0);
  req2->paddr_ = 0;
  testPort_->send(std::move(req2));

  // Should receive immediate response
  ASSERT_NE(recv_.resp, nullptr);
  EXPECT_TRUE(recv_.resp->isResponse());
  EXPECT_TRUE(recv_.resp->isRead());
  EXPECT_FALSE(recv_.resp->isFaulty());
  EXPECT_EQ(recv_.resp->payload(), data);
}

TEST_F(FixedLatencyMemoryTest, SystemPortIgnoredRequests) {
  createMem(2);
  connection_.connect(sysPort_, testPort_);

  memory_->sendUntimedData(std::vector<char>(50, 'X'), 0, 50);
  std::vector<char> expected(10, 'X');
  std::vector<char> data(10, 'a');

  auto req1 = MemPacket::createWriteRequest(0, 10, 1, 0, 0, data);
  req1->paddr_ = 0;
  req1->markAsIgnored();
  testPort_->send(std::move(req1));

  // Should receive immediate response
  ASSERT_NE(recv_.resp, nullptr);
  EXPECT_TRUE(recv_.resp->isResponse());
  EXPECT_TRUE(recv_.resp->isWrite());
  EXPECT_FALSE(recv_.resp->isFaulty());
  EXPECT_TRUE(recv_.resp->ignore());
  EXPECT_EQ(memory_->getUntimedData(0, 10), expected);

  recv_.resp = nullptr;

  auto req2 = MemPacket::createReadRequest(0, 10, 2, 0, 0);
  req2->paddr_ = 0;
  req2->markAsIgnored();
  testPort_->send(std::move(req2));

  // Should receive immediate response
  ASSERT_NE(recv_.resp, nullptr);
  EXPECT_TRUE(recv_.resp->isResponse());
  EXPECT_TRUE(recv_.resp->isRead());
  EXPECT_FALSE(recv_.resp->isFaulty());
  EXPECT_TRUE(recv_.resp->ignore());
  EXPECT_EQ(recv_.resp->payload(), std::vector<char>(10, '\0'));
}

TEST_F(FixedLatencyMemoryTest, SystemPortResponseSentAsRequestIsFaulty) {
  createMem(2);
  connection_.connect(sysPort_, testPort_);

  auto req = MemPacket::createReadRequest(0, 10, 1, 0, 0);
  req->paddr_ = 0;
  req->turnIntoReadResponse(std::vector<char>(10, '0'));

  testing::internal::CaptureStderr();
  testPort_->send(std::move(req));
  std::string str = testing::internal::GetCapturedStderr();
  EXPECT_EQ(str,
            "[SimEng:FixedLatencyMemory] Invalid MemPacket type for requesting "
            "access to memory. Requests to memory should either be of type "
            "READ_REQUEST or WRITE_REQUEST.\n");

  ASSERT_NE(recv_.resp, nullptr);
  EXPECT_TRUE(recv_.resp->isFaulty());
}

TEST_F(FixedLatencyMemoryTest, ResponseSentAsRequestIsFaulty) {
  createMem(2);
  connection_.connect(memPort_, testPort_);

  auto req = MemPacket::createReadRequest(0, 10, 1, 0, 0);
  req->paddr_ = 0;
  req->turnIntoReadResponse(std::vector<char>(10, '0'));

  testPort_->send(std::move(req));

  ASSERT_EQ(recv_.resp, nullptr);
  memory_->tick();
  ASSERT_EQ(recv_.resp, nullptr);

  testing::internal::CaptureStderr();
  memory_->tick();
  std::string str = testing::internal::GetCapturedStderr();
  EXPECT_EQ(str,
            "[SimEng:FixedLatencyMemory] Invalid MemPacket type for requesting "
            "access to memory. Requests to memory should either be of type "
            "READ_REQUEST or WRITE_REQUEST.\n");

  ASSERT_NE(recv_.resp, nullptr);
  EXPECT_TRUE(recv_.resp->isFaulty());
}

}  // namespace