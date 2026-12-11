#include <gtest/gtest.h>

#include <memory>
#include <vector>

#include "../ConfigInit.hh"
#include "../MockInstruction.hh"
#include "gmock/gmock.h"
#include "simeng/Instruction.hh"
#include "simeng/Port.hh"
#include "simeng/RegisterValue.hh"
#include "simeng/config/ModelConfig.hh"
#include "simeng/config/SimInfo.hh"
#include "simeng/memory/MMU.hh"
#include "simeng/memory/Mem.hh"
#include "simeng/memory/MemRequests.hh"
#include "simeng/memory/SimpleMem.hh"

using namespace testing;
using namespace simeng::memory;

namespace {
std::shared_ptr<NiceMock<simeng::MockInstruction>> makeInsn(
    std::vector<MemoryAccessTarget> targets) {
  auto insn = std::make_shared<NiceMock<simeng::MockInstruction>>();

  // Copy targets into the action so span stays active for life of mock
  auto tgts =
      std::make_shared<std::vector<MemoryAccessTarget>>(std::move(targets));
  ON_CALL(*insn, getGeneratedAddresses()).WillByDefault([tgts]() {
    return simeng::span<const MemoryAccessTarget>(tgts->data(), tgts->size());
  });
  return insn;
}

[[maybe_unused]] std::shared_ptr<NiceMock<simeng::MockInstruction>> makeLoad(
    std::vector<MemoryAccessTarget> targets) {
  auto insn = makeInsn(targets);
  insn->setDataPending(targets.size());
  insn->delegateSupplyData();
  return insn;
}

[[maybe_unused]] std::shared_ptr<NiceMock<simeng::MockInstruction>> makeStore(
    std::vector<MemoryAccessTarget> targets) {
  auto insn = makeInsn(targets);
  return insn;
}

class MMUTest : public ::testing::Test {
 protected:
  void initConfig(bool isExclusive = true, std::string mode = "outoforder",
                  uint16_t permittedLoads = 2, uint16_t permittedStores = 1,
                  uint16_t permittedRequests = 2,
                  uint16_t permittedPackets = 2) {
    simeng::ConfigInit(
        simeng::config::ISA::AArch64,
        "{Core: {Simulation-Mode: " + mode +
            ", Vector-Length: 128, "
            "Streaming-Vector-Length: 128}, "
            "Process-Image: {Stack-Size: 10000}, "
            "Memory-Hierarchy: {"
            "  Cache-Line-Width: 256,"
            "  DRAM: {Size: 4194304}},"
            "LSQ-L1-Interface: {"
            "  Exclusive: " +
            (isExclusive ? std::string("True") : std::string("False")) +
            ","
            "  Load-Bandwidth: 128,"
            "  Store-Bandwidth: 64,"
            "  Permitted-Packets-Per-Cycle: " +
            std::to_string(permittedPackets) +
            ","
            "  Permitted-Requests-Per-Cycle: " +
            std::to_string(permittedRequests) +
            ","
            "  Permitted-Loads-Per-Cycle: " +
            std::to_string(permittedLoads) +
            ","
            "  Permitted-Stores-Per-Cycle: " +
            std::to_string(permittedStores) +
            "},"
            "CPU-Info: {Generate-Special-Dir: False}}");

    memory_ = std::make_shared<simeng::memory::SimpleMem>(
        simeng::config::SimInfo::getConfig()["Memory-Hierarchy"]["DRAM"]["Size"]
            .as<uint64_t>());
    memPort_ = memory_->initMemPort();
    mmu_ = std::make_shared<simeng::memory::MMU>(translator_, []() {});
    mmuPort_ = mmu_->initPort();
    connection_.connect(memPort_, mmuPort_);
  }

  void tickUntilIdle(uint64_t maxTicks = 1000) {
    uint64_t ticks = 0;
    while (mmu_->hasPendingRequests() && ticks < maxTicks) {
      mmu_->tick();
      ticks++;
    }
    ASSERT_FALSE(mmu_->hasPendingRequests()) << "MMU did not drain";
  }

  VAddrTranslator translator_ = [](uint64_t vaddr, uint64_t pid,
                                   bool reverse) -> uint64_t { return vaddr; };

  std::shared_ptr<Mem> memory_;
  std::shared_ptr<simeng::Port<std::unique_ptr<MemPacket>>> memPort_;
  std::shared_ptr<MMU> mmu_;
  std::shared_ptr<simeng::Port<std::unique_ptr<MemPacket>>> mmuPort_;
  simeng::PortMediator<std::unique_ptr<MemPacket>> connection_;
};

TEST_F(MMUTest, InsnRead) {
  initConfig();

  uint64_t value = 0xDEADBEEFCAFEF00D;
  EXPECT_EQ(mmu_->requestWrite({0x100, 8}, simeng::RegisterValue(value, 8)),
            requestSuccess::SUCCESS);
  tickUntilIdle();

  mmu_->requestInstrRead({0x100, 8});
  tickUntilIdle();

  auto completed = mmu_->getCompletedInstrReads();
  ASSERT_EQ(completed.size(), 1);
  auto first = completed[0];
  EXPECT_EQ(first.target.vaddr, 0x100);
  EXPECT_EQ(first.target.size, 8);
  EXPECT_EQ(first.data.get<uint64_t>(), value);

  mmu_->clearCompletedIntrReads();
  EXPECT_EQ(mmu_->getCompletedInstrReads().size(), 0);
}

TEST_F(MMUTest, LoadAligned) {
  initConfig();

  uint64_t value = 0x1122334455667788;
  EXPECT_EQ(mmu_->requestWrite({0x100, 8}, simeng::RegisterValue(value, 8)),
            requestSuccess::SUCCESS);
  tickUntilIdle();

  auto instr = makeLoad({{0x100, 8}});
  EXPECT_EQ(mmu_->requestRead(instr), requestSuccess::SUCCESS);
  EXPECT_TRUE(mmu_->hasPendingRequests());
  EXPECT_FALSE(instr->hasAllData());
  EXPECT_EQ(mmu_->getNumDataReads(), 0);
  EXPECT_EQ(mmu_->getNumDataWrites(), 1);
  EXPECT_CALL(*instr,
              supplyData(0x100, Property(&simeng::RegisterValue::get<uint64_t>,
                                         value)));

  tickUntilIdle();

  EXPECT_FALSE(mmu_->hasPendingRequests());
  EXPECT_TRUE(instr->hasAllData());
  EXPECT_EQ(mmu_->getNumDataReads(), 1);
  EXPECT_EQ(mmu_->getNumDataWrites(), 1);
}

TEST_F(MMUTest, LoadMultiTarget) {
  initConfig();

  uint64_t value1 = 0x1122334455667788;
  uint64_t value2 = 0x99AABBCCDDEEFF11;
  EXPECT_EQ(mmu_->requestWrite({0x100, 8}, simeng::RegisterValue(value1, 8)),
            requestSuccess::SUCCESS);
  EXPECT_EQ(mmu_->requestWrite({0x200, 8}, simeng::RegisterValue(value2, 8)),
            requestSuccess::SUCCESS);
  tickUntilIdle();

  auto instr = makeLoad({{0x100, 8}, {0x200, 8}});
  EXPECT_EQ(mmu_->requestRead(instr), requestSuccess::SUCCESS);
  EXPECT_TRUE(mmu_->hasPendingRequests());
  EXPECT_FALSE(instr->hasAllData());
  EXPECT_EQ(mmu_->getNumDataReads(), 0);
  EXPECT_EQ(mmu_->getNumDataWrites(), 2);
  EXPECT_CALL(*instr,
              supplyData(0x100, Property(&simeng::RegisterValue::get<uint64_t>,
                                         value1)));
  EXPECT_CALL(*instr,
              supplyData(0x200, Property(&simeng::RegisterValue::get<uint64_t>,
                                         value2)));

  tickUntilIdle();

  EXPECT_FALSE(mmu_->hasPendingRequests());
  EXPECT_TRUE(instr->hasAllData());
  EXPECT_EQ(mmu_->getNumDataReads(), 2);
  EXPECT_EQ(mmu_->getNumDataWrites(), 2);
}

TEST_F(MMUTest, LoadSplitAcrossCacheLine) {
  initConfig();

  uint64_t value = 0x1122334455667788;
  EXPECT_EQ(mmu_->requestWrite({0x2FC, 8}, simeng::RegisterValue(value, 8)),
            requestSuccess::SUCCESS);
  tickUntilIdle();

  auto instr = makeLoad({{0x2FC, 8}});
  EXPECT_EQ(mmu_->requestRead(instr), requestSuccess::SUCCESS);
  EXPECT_TRUE(mmu_->hasPendingRequests());
  EXPECT_FALSE(instr->hasAllData());
  EXPECT_EQ(mmu_->getNumDataReads(), 0);
  EXPECT_EQ(mmu_->getNumDataWrites(), 2);
  EXPECT_CALL(*instr,
              supplyData(0x2FC, Property(&simeng::RegisterValue::get<uint64_t>,
                                         value)));

  tickUntilIdle();

  EXPECT_FALSE(mmu_->hasPendingRequests());
  EXPECT_TRUE(instr->hasAllData());
  EXPECT_EQ(mmu_->getNumDataReads(), 2);
  EXPECT_EQ(mmu_->getNumDataWrites(), 2);
}

TEST_F(MMUTest, StoreAligned) {
  initConfig();

  uint64_t value = 0x1122334455667788;
  std::vector<simeng::RegisterValue> data = {simeng::RegisterValue(value, 8)};

  auto instr = makeStore({{0x100, 8}});
  EXPECT_EQ(mmu_->requestWrite(instr, {data.data(), data.size()}),
            requestSuccess::SUCCESS);
  EXPECT_TRUE(mmu_->hasPendingRequests());
  EXPECT_EQ(mmu_->getNumDataWrites(), 0);

  tickUntilIdle();

  EXPECT_FALSE(mmu_->hasPendingRequests());
  EXPECT_EQ(mmu_->getNumDataWrites(), 1);
  EXPECT_EQ(mmu_->getNumDataReads(), 0);

  instr = makeLoad({{0x100, 8}});
  EXPECT_CALL(*instr,
              supplyData(0x100, Property(&simeng::RegisterValue::get<uint64_t>,
                                         value)));
  EXPECT_EQ(mmu_->requestRead(instr), requestSuccess::SUCCESS);
  tickUntilIdle();

  EXPECT_FALSE(mmu_->hasPendingRequests());
  EXPECT_EQ(mmu_->getNumDataReads(), 1);
  EXPECT_EQ(mmu_->getNumDataWrites(), 1);
  EXPECT_TRUE(instr->hasAllData());
}

TEST_F(MMUTest, StoreSplitAcrossCacheLine) {
  initConfig();

  uint64_t value = 0x1122334455667788;
  std::vector<simeng::RegisterValue> data = {simeng::RegisterValue(value, 8)};

  auto instr = makeStore({{0x2FC, 8}});
  EXPECT_EQ(mmu_->requestWrite(instr, {data.data(), data.size()}),
            requestSuccess::SUCCESS);
  EXPECT_TRUE(mmu_->hasPendingRequests());
  EXPECT_EQ(mmu_->getNumDataWrites(), 0);

  tickUntilIdle();

  EXPECT_FALSE(mmu_->hasPendingRequests());
  EXPECT_EQ(mmu_->getNumDataReads(), 0);
  EXPECT_EQ(mmu_->getNumDataWrites(), 2);

  instr = makeLoad({{0x2FC, 8}});
  EXPECT_CALL(*instr,
              supplyData(0x2FC, Property(&simeng::RegisterValue::get<uint64_t>,
                                         value)));
  EXPECT_EQ(mmu_->requestRead(instr), requestSuccess::SUCCESS);
  tickUntilIdle();

  EXPECT_FALSE(mmu_->hasPendingRequests());
  EXPECT_EQ(mmu_->getNumDataReads(), 2);
  EXPECT_EQ(mmu_->getNumDataWrites(), 2);
  EXPECT_TRUE(instr->hasAllData());
}

TEST_F(MMUTest, StoreMultiTarget) {
  initConfig();

  uint64_t value1 = 0x1122334455667788;
  uint64_t value2 = 0x99AABBCCDDEEFF11;
  auto instr = makeStore({{0x100, 8}, {0x200, 8}});

  std::vector<simeng::RegisterValue> data = {simeng::RegisterValue(value1, 8),
                                             simeng::RegisterValue(value2, 8)};

  EXPECT_EQ(mmu_->requestWrite(instr, {data.data(), data.size()}),
            requestSuccess::SUCCESS);
  tickUntilIdle();
  EXPECT_EQ(mmu_->getNumDataWrites(), 2);

  instr = makeLoad({{0x100, 8}, {0x200, 8}});
  EXPECT_EQ(mmu_->requestRead(instr), requestSuccess::SUCCESS);
  EXPECT_TRUE(mmu_->hasPendingRequests());
  EXPECT_FALSE(instr->hasAllData());
  EXPECT_EQ(mmu_->getNumDataReads(), 0);
  EXPECT_EQ(mmu_->getNumDataWrites(), 2);
  EXPECT_CALL(*instr,
              supplyData(0x100, Property(&simeng::RegisterValue::get<uint64_t>,
                                         value1)));
  EXPECT_CALL(*instr,
              supplyData(0x200, Property(&simeng::RegisterValue::get<uint64_t>,
                                         value2)));

  tickUntilIdle();

  EXPECT_FALSE(mmu_->hasPendingRequests());
  EXPECT_TRUE(instr->hasAllData());
  EXPECT_EQ(mmu_->getNumDataReads(), 2);
  EXPECT_EQ(mmu_->getNumDataWrites(), 2);
}

TEST_F(MMUTest, UntimedTargetWrite) {
  initConfig();

  uint64_t value = 0x1122334455667788;

  EXPECT_EQ(mmu_->requestWrite({0x100, 8}, simeng::RegisterValue(value, 8)),
            requestSuccess::SUCCESS);
  EXPECT_TRUE(mmu_->hasPendingRequests());
  EXPECT_EQ(mmu_->getNumDataWrites(), 0);
  EXPECT_EQ(memory_->getUntimedData(0x100, 8), std::vector<char>(8, '\0'));

  // Request should take one tick
  mmu_->tick();

  EXPECT_FALSE(mmu_->hasPendingRequests());
  EXPECT_EQ(mmu_->getNumDataWrites(), 1);
  EXPECT_EQ(mmu_->getNumDataReads(), 0);
  uint64_t after;
  memcpy(&after, memory_->getUntimedData(0x100, 8).data(), 8);
  EXPECT_EQ(after, value);
}

TEST_F(MMUTest, HasAllDataEarlyReturn) {
  initConfig();

  auto instr = makeLoad({{0x100, 8}});
  instr->setDataPending(0);  // Already has data

  EXPECT_CALL(*instr, supplyData(_, _)).Times(0);
  EXPECT_EQ(mmu_->requestRead(instr), requestSuccess::SUCCESS);
  EXPECT_FALSE(mmu_->hasPendingRequests());

  mmu_->tick();
  EXPECT_EQ(mmu_->getNumDataReads(), 0);
}

TEST_F(MMUTest, ExclusiveBlocksStoreBehindLoad) {
  initConfig(true);

  uint64_t value = 0x1122334455667788;
  std::vector<simeng::RegisterValue> data = {simeng::RegisterValue(value, 8)};

  auto instr = makeLoad({{0x100, 8}});
  EXPECT_EQ(mmu_->requestRead(instr), requestSuccess::SUCCESS);

  auto instr2 = makeStore({{0x100, 8}});
  EXPECT_EQ(mmu_->requestWrite(instr2, {data.data(), data.size()}),
            requestSuccess::LIMIT);

  tickUntilIdle();

  EXPECT_EQ(mmu_->requestWrite(instr2, {data.data(), data.size()}),
            requestSuccess::SUCCESS);
}

TEST_F(MMUTest, ExclusiveBlocksLoadBehindStore) {
  initConfig(true);

  uint64_t value = 0x1122334455667788;
  std::vector<simeng::RegisterValue> data = {simeng::RegisterValue(value, 8)};

  auto instr2 = makeStore({{0x100, 8}});
  EXPECT_EQ(mmu_->requestWrite(instr2, {data.data(), data.size()}),
            requestSuccess::SUCCESS);

  auto instr = makeLoad({{0x100, 8}});
  EXPECT_EQ(mmu_->requestRead(instr), requestSuccess::LIMIT);

  tickUntilIdle();

  EXPECT_EQ(mmu_->requestRead(instr), requestSuccess::SUCCESS);
}

TEST_F(MMUTest, NonExclusiveTotalLimit) {
  initConfig(false, "outoforder", 2, 1, 2, 2);

  uint64_t value = 0x1122334455667788;
  std::vector<simeng::RegisterValue> data = {simeng::RegisterValue(value, 8)};

  auto instr = makeLoad({{0x100, 8}});
  EXPECT_EQ(mmu_->requestRead(instr), requestSuccess::SUCCESS);

  auto instr2 = makeStore({{0x100, 8}});
  EXPECT_EQ(mmu_->requestWrite(instr2, {data.data(), data.size()}),
            requestSuccess::SUCCESS);

  auto instr3 = makeLoad({{0x200, 8}});
  EXPECT_EQ(mmu_->requestRead(instr3), requestSuccess::LIMIT);

  tickUntilIdle();

  EXPECT_EQ(mmu_->requestRead(instr3), requestSuccess::SUCCESS);

  tickUntilIdle();

  EXPECT_TRUE(instr3->hasAllData());
}

TEST_F(MMUTest, LoadLimit) {
  initConfig(false, "outoforder", 2, 1, 4, 2);

  auto instr = makeLoad({{0x100, 8}});
  EXPECT_EQ(mmu_->requestRead(instr), requestSuccess::SUCCESS);

  auto instr2 = makeLoad({{0x100, 8}});
  EXPECT_EQ(mmu_->requestRead(instr2), requestSuccess::SUCCESS);

  auto instr3 = makeLoad({{0x200, 8}});
  EXPECT_EQ(mmu_->requestRead(instr3), requestSuccess::LIMIT);

  tickUntilIdle();
  EXPECT_EQ(mmu_->requestRead(instr3), requestSuccess::SUCCESS);
  tickUntilIdle();
  EXPECT_TRUE(instr3->hasAllData());
}

TEST_F(MMUTest, StoreLimit) {
  initConfig(false, "outoforder", 2, 1, 2, 2);

  uint64_t value = 0x1122334455667788;
  std::vector<simeng::RegisterValue> data = {simeng::RegisterValue(value, 8)};

  auto instr = makeStore({{0x100, 8}});
  EXPECT_EQ(mmu_->requestWrite(instr, {data.data(), data.size()}),
            requestSuccess::SUCCESS);

  auto instr2 = makeStore({{0x100, 8}});
  EXPECT_EQ(mmu_->requestWrite(instr2, {data.data(), data.size()}),
            requestSuccess::LIMIT);

  tickUntilIdle();
  EXPECT_EQ(mmu_->requestWrite(instr2, {data.data(), data.size()}),
            requestSuccess::SUCCESS);
}

TEST_F(MMUTest, PacketLimit) {
  initConfig(false, "outoforder", 2, 1, 2, 1);

  // Cross cache-line load requires 2 requests
  auto instr = makeLoad({{0x2FC, 8}});
  EXPECT_EQ(mmu_->requestRead(instr), requestSuccess::SUCCESS);
  EXPECT_TRUE(mmu_->hasPendingRequests());
  EXPECT_EQ(mmu_->getNumDataReads(), 0);

  mmu_->tick();

  EXPECT_TRUE(mmu_->hasPendingRequests());
  EXPECT_EQ(mmu_->getNumDataReads(), 1);

  mmu_->tick();

  EXPECT_FALSE(mmu_->hasPendingRequests());
  EXPECT_EQ(mmu_->getNumDataReads(), 2);
}

TEST_F(MMUTest, LoadBandwidth) {
  initConfig(false, "outoforder", 2, 1, 2, 2);

  // Two 100-byte packets in different cache lines; only one fits in the
  // 128-byte load bandwidth per tick
  auto instr = makeLoad({{0x0, 100}, {0x100, 100}});
  EXPECT_EQ(mmu_->requestRead(instr), requestSuccess::SUCCESS);
  EXPECT_EQ(mmu_->getNumDataReads(), 0);

  mmu_->tick();
  EXPECT_EQ(mmu_->getNumDataReads(), 1);
  EXPECT_FALSE(instr->hasAllData());

  mmu_->tick();
  EXPECT_EQ(mmu_->getNumDataReads(), 2);
  EXPECT_TRUE(instr->hasAllData());
  EXPECT_FALSE(mmu_->hasPendingRequests());
}

TEST_F(MMUTest, StoreBandwidth) {
  initConfig(false, "outoforder", 2, 1, 2, 2);

  std::vector<char> value1(40, 'X');
  std::vector<char> value2(40, 'Y');
  std::vector<simeng::RegisterValue> data = {
      simeng::RegisterValue(value1.data(), value1.size()),
      simeng::RegisterValue(value2.data(), value2.size())};

  // Two 40-byte packets in different cache lines; only one fits in the
  // 64-byte store bandwidth per tick
  auto instr = makeStore({{0x0, 40}, {0x100, 40}});
  EXPECT_EQ(mmu_->requestWrite(instr, {data.data(), data.size()}),
            requestSuccess::SUCCESS);
  EXPECT_EQ(mmu_->getNumDataWrites(), 0);
  EXPECT_TRUE(mmu_->hasPendingRequests());

  mmu_->tick();
  EXPECT_EQ(mmu_->getNumDataWrites(), 1);
  EXPECT_TRUE(mmu_->hasPendingRequests());

  EXPECT_EQ(memory_->getUntimedData(0x0, 40), value1);
  EXPECT_EQ(memory_->getUntimedData(0x100, 40), std::vector<char>(40, '\0'));

  mmu_->tick();
  EXPECT_EQ(mmu_->getNumDataWrites(), 2);
  EXPECT_FALSE(mmu_->hasPendingRequests());

  EXPECT_EQ(memory_->getUntimedData(0x0, 40), value1);
  EXPECT_EQ(memory_->getUntimedData(0x100, 40), value2);
}

TEST_F(MMUTest, EmulationLiftsLimits) {
  initConfig(false, "emulation", 1, 1, 1, 1);

  std::vector<char> value1(40, 'X');
  std::vector<char> value2(40, 'Y');
  std::vector<simeng::RegisterValue> data1 = {
      simeng::RegisterValue(value1.data(), value1.size()),
      simeng::RegisterValue(value2.data(), value2.size())};
  auto store = makeStore({{0x0, 40}, {0x100, 40}});
  EXPECT_EQ(mmu_->requestWrite(store, {data1.data(), data1.size()}),
            requestSuccess::SUCCESS);

  std::vector<simeng::RegisterValue> data2 = {
      simeng::RegisterValue(value1.data(), value1.size())};
  auto store2 = makeStore({{0x200, 40}});
  EXPECT_EQ(mmu_->requestWrite(store2, {data2.data(), data2.size()}),
            requestSuccess::SUCCESS);

  EXPECT_EQ(mmu_->getNumDataWrites(), 0);
  EXPECT_TRUE(mmu_->hasPendingRequests());

  mmu_->tick();
  EXPECT_EQ(mmu_->getNumDataWrites(), 3);
  EXPECT_FALSE(mmu_->hasPendingRequests());

  auto load1 = makeLoad({{0x0, 40}, {0x100, 40}});
  EXPECT_EQ(mmu_->requestRead(load1), requestSuccess::SUCCESS);
  EXPECT_EQ(mmu_->getNumDataReads(), 0);
  EXPECT_TRUE(mmu_->hasPendingRequests());
  EXPECT_CALL(*load1, supplyData(0x0, data1[0]));
  EXPECT_CALL(*load1, supplyData(0x100, data1[1]));

  auto load2 = makeLoad({{0x200, 40}});
  EXPECT_EQ(mmu_->requestRead(load2), requestSuccess::SUCCESS);
  EXPECT_CALL(*load2, supplyData(0x200, data2[0]));

  mmu_->tick();
  EXPECT_EQ(mmu_->getNumDataReads(), 3);
  EXPECT_FALSE(mmu_->hasPendingRequests());
}

}  // namespace