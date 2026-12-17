#include "../ConfigInit.hh"
#include "../MockInstruction.hh"
#include "../MockMMU.hh"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "simeng/Instruction.hh"
#include "simeng/RegisterValue.hh"
#include "simeng/memory/MemRequests.hh"
#include "simeng/pipeline/LoadStoreQueue.hh"

using ::testing::_;
using ::testing::AtLeast;
using ::testing::Invoke;
using ::testing::NiceMock;
using ::testing::Property;
using ::testing::Return;
using ::testing::Truly;

namespace simeng {
namespace pipeline {

const uint8_t MAX_LOADS = 32;
const uint8_t MAX_STORES = 32;
const uint8_t MAX_COMBINED = 64;

class MockForwardOperandsHandler {
 public:
  MOCK_METHOD2(forwardOperands,
               void(const span<Register>, const span<RegisterValue>));
};

class LoadStoreQueueTest : public ::testing::TestWithParam<bool> {
 public:
  LoadStoreQueueTest()
      : completionSlots({{1, nullptr}}),
        addresses({{0, 1}}),
        addressesSpan({addresses.data(), addresses.size()}),
        data({RegisterValue(static_cast<uint8_t>(1))}),
        dataSpan({data.data(), data.size()}),
        loadUop(new NiceMock<MockInstruction>()),
        loadUop2(new NiceMock<MockInstruction>()),
        storeUop(new NiceMock<MockInstruction>()),
        storeUop2(new NiceMock<MockInstruction>()),
        loadStoreUop(new NiceMock<MockInstruction>()),
        loadUopPtr(loadUop),
        loadUopPtr2(loadUop2),
        storeUopPtr(storeUop),
        storeUopPtr2(storeUop2),
        loadStoreUopPtr(loadStoreUop),
        mmu(std::make_shared<NiceMock<MockMMU>>()) {
    // Set up sensible return values for the load uop
    ON_CALL(*loadUop, isLoad()).WillByDefault(Return(true));
    ON_CALL(*loadUop, getGeneratedAddresses())
        .WillByDefault(Return(addressesSpan));
    loadUop->setDataPending(1);
    loadUop2->setDataPending(1);
    loadStoreUop->setDataPending(1);

    // Set up sensible return values for the store uop
    ON_CALL(*storeUop, isStoreAddress()).WillByDefault(Return(true));
    ON_CALL(*storeUop, isStoreData()).WillByDefault(Return(true));
    ON_CALL(*storeUop, getGeneratedAddresses())
        .WillByDefault(Return(addressesSpan));
    ON_CALL(*storeUop, getData()).WillByDefault(Return(dataSpan));
  }

 protected:
  LoadStoreQueue getQueue() {
    if (GetParam()) {
      // Combined queue
      return LoadStoreQueue(
          MAX_COMBINED, mmu, {completionSlots.data(), completionSlots.size()},
          [this](auto registers, auto values) {
            forwardOperandsHandler.forwardOperands(registers, values);
          },
          [this](auto uop) { raisedExceptions.push_back(uop); });
    } else {
      // Split queue
      return LoadStoreQueue(
          MAX_LOADS, MAX_STORES, mmu,
          {completionSlots.data(), completionSlots.size()},
          [this](auto registers, auto values) {
            forwardOperandsHandler.forwardOperands(registers, values);
          },
          [this](auto uop) { raisedExceptions.push_back(uop); });
    }
  }

  /** Constructs and executes a potential read-after-write memory access
   * sequence in the supplied queue, and returns `true` if the queue detected a
   * memory order violation. */
  bool executeRAWSequence(LoadStoreQueue& queue) {
    // Load uop comes sequentially after the store uop, and potentially reads
    // from the same address the store writes to
    storeUop->setSequenceId(0);
    storeUop->setInstructionId(0);
    loadUop->setSequenceId(1);
    loadUop->setInstructionId(1);

    // Add the memory operations to the queue in program order
    queue.addStore(storeUopPtr);
    queue.addLoad(loadUopPtr);

    // Trigger the load first, so it might incorrectly read what was in memory
    // before the store
    queue.startLoad(loadUopPtr);
    loadUop->setExecuted(true);
    loadUop->setCommitReady();

    // Supply data to storeUop
    queue.supplyStoreData(storeUopPtr);

    // Trigger the store, and return any violation
    // TODO: Once a memory interface is in place, ensure the load was
    // resolved before triggering the store
    storeUop->setCommitReady();
    return queue.commitStore(storeUopPtr);
  }

  std::vector<pipeline::PipelineBuffer<std::shared_ptr<Instruction>>>
      completionSlots;

  std::vector<memory::MemoryAccessTarget> addresses;
  span<const memory::MemoryAccessTarget> addressesSpan;

  std::vector<RegisterValue> data;
  span<const RegisterValue> dataSpan;

  NiceMock<MockInstruction>* loadUop;
  NiceMock<MockInstruction>* loadUop2;
  NiceMock<MockInstruction>* storeUop;
  NiceMock<MockInstruction>* storeUop2;
  NiceMock<MockInstruction>* loadStoreUop;

  std::shared_ptr<Instruction> loadUopPtr;
  std::shared_ptr<Instruction> loadUopPtr2;
  std::shared_ptr<Instruction> storeUopPtr;
  std::shared_ptr<Instruction> storeUopPtr2;
  std::shared_ptr<Instruction> loadStoreUopPtr;

  NiceMock<MockForwardOperandsHandler> forwardOperandsHandler;

  // The MMU base class reads the config, so it must be initialised first
  ConfigInit configInit = ConfigInit(config::ISA::AArch64, "");

  std::shared_ptr<NiceMock<MockMMU>> mmu;

  // Instructions passed to the queue's raiseException callback
  std::vector<std::shared_ptr<Instruction>> raisedExceptions;
};

// Test that a split queue can be constructed correctly
TEST_F(LoadStoreQueueTest, SplitQueue) {
  LoadStoreQueue queue = LoadStoreQueue(
      MAX_LOADS, MAX_STORES, mmu, {nullptr, 0},
      [](auto registers, auto values) {}, [](auto uop) {});

  EXPECT_EQ(queue.isCombined(), false);
  EXPECT_EQ(queue.getLoadQueueSpace(), MAX_LOADS);
  EXPECT_EQ(queue.getStoreQueueSpace(), MAX_STORES);
  EXPECT_EQ(queue.getTotalSpace(), MAX_LOADS + MAX_STORES);
}

// Test that a combined queue can be constructed correctly
TEST_F(LoadStoreQueueTest, CombinedQueue) {
  LoadStoreQueue queue = LoadStoreQueue(
      MAX_COMBINED, mmu, {nullptr, 0}, [](auto registers, auto values) {},
      [](auto uop) {});

  EXPECT_EQ(queue.isCombined(), true);
  EXPECT_EQ(queue.getLoadQueueSpace(), MAX_COMBINED);
  EXPECT_EQ(queue.getStoreQueueSpace(), MAX_COMBINED);
  EXPECT_EQ(queue.getTotalSpace(), MAX_COMBINED);
}

// Tests that a load can be added to the queue
TEST_P(LoadStoreQueueTest, AddLoad) {
  auto queue = getQueue();
  auto initialLoadSpace = queue.getLoadQueueSpace();
  auto initialStoreSpace = queue.getStoreQueueSpace();
  auto initialTotalSpace = queue.getTotalSpace();

  queue.addLoad(loadUopPtr);

  EXPECT_EQ(queue.getLoadQueueSpace(), initialLoadSpace - 1);
  EXPECT_EQ(queue.getTotalSpace(), initialTotalSpace - 1);

  if (queue.isCombined()) {
    // Combined queue: adding a load should reduce space for stores
    EXPECT_EQ(queue.getStoreQueueSpace(), initialStoreSpace - 1);
  } else {
    // Split queue: adding a load shouldn't affect space for stores
    EXPECT_EQ(queue.getStoreQueueSpace(), initialStoreSpace);
  }
}

// Tests that a store can be added to the queue
TEST_P(LoadStoreQueueTest, AddStore) {
  auto queue = getQueue();
  auto initialLoadSpace = queue.getLoadQueueSpace();
  auto initialStoreSpace = queue.getStoreQueueSpace();
  auto initialTotalSpace = queue.getTotalSpace();

  queue.addStore(storeUopPtr);

  EXPECT_EQ(queue.getStoreQueueSpace(), initialStoreSpace - 1);
  EXPECT_EQ(queue.getTotalSpace(), initialTotalSpace - 1);

  if (queue.isCombined()) {
    // Combined queue: adding a store should reduce space for loads
    EXPECT_EQ(queue.getLoadQueueSpace(), initialLoadSpace - 1);
  } else {
    // Split queue: adding a store shouldn't affect space for loads
    EXPECT_EQ(queue.getLoadQueueSpace(), initialLoadSpace);
  }
}

// Tests that a queue can purge flushed load instructions
TEST_P(LoadStoreQueueTest, PurgeFlushedLoad) {
  auto queue = getQueue();
  auto initialLoadSpace = queue.getLoadQueueSpace();

  // Set load instruction attributes
  loadUop->setSequenceId(0);
  loadUop->setInstructionId(0);
  loadUop2->setSequenceId(1);
  loadUop2->setInstructionId(1);

  EXPECT_CALL(*loadUop, getGeneratedAddresses())
      .Times(AtLeast(1))
      .WillRepeatedly(Return(addressesSpan));
  EXPECT_CALL(*loadUop2, getGeneratedAddresses())
      .Times(AtLeast(1))
      .WillRepeatedly(Return(addressesSpan));
  EXPECT_CALL(*loadUop, execute()).Times(0);

  // Add loads to LSQ
  queue.addLoad(loadUopPtr);
  queue.addLoad(loadUopPtr2);

  // Start the first load so that its accesses can be added to
  // requestLoadQueue_/requestedLoads_ and expect a memory access to be
  // performed
  queue.startLoad(loadUopPtr);
  EXPECT_CALL(*mmu, requestRead(loadUopPtr)).Times(1);
  queue.tick();

  loadUop->setDataPending(0);

  // Start the second load so that its accesses can be added to
  // requestLoadQueue_/requestedLoads_ but flush it before it can perform a
  // memory access
  queue.startLoad(loadUopPtr2);
  loadUop->setFlushed();
  loadUop2->setFlushed();
  queue.purgeFlushed();

  // Expect no activity regarding memory accesses or the passing of the load
  // instruction to the output buffer
  EXPECT_CALL(*mmu, requestRead(loadUopPtr2)).Times(0);
  queue.tick();

  EXPECT_EQ(completionSlots[0].getTailSlots()[0], nullptr);
  EXPECT_EQ(queue.getLoadQueueSpace(), initialLoadSpace);
}

// Tests that a queue can purge flushed store instructions
TEST_P(LoadStoreQueueTest, PurgeFlushedStore) {
  auto queue = getQueue();
  auto initialStoreSpace = queue.getStoreQueueSpace();
  queue.addStore(storeUopPtr);

  storeUop->setFlushed();
  queue.purgeFlushed();

  EXPECT_EQ(queue.getStoreQueueSpace(), initialStoreSpace);
}

// Tests that a queue can perform a load
TEST_P(LoadStoreQueueTest, Load) {
  loadUop->setSequenceId(1);
  auto queue = getQueue();

  // Set load instruction attributes
  EXPECT_CALL(*loadUop, getGeneratedAddresses())
      .Times(AtLeast(1))
      .WillRepeatedly(Return(addressesSpan));
  loadUop->setLSQLatency(3);

  // Begin load in LSQ
  queue.addLoad(loadUopPtr);
  queue.startLoad(loadUopPtr);

  EXPECT_CALL(*mmu, requestRead(_)).Times(0);

  queue.tick();
  queue.tick();

  EXPECT_EQ(completionSlots[0].getTailSlots()[0].get(), nullptr);

  // Check that a read request is made to the memory interface
  EXPECT_CALL(*mmu, requestRead(loadUopPtr)).Times(1);

  queue.tick();
  queue.tick();

  // Request should not complete while instruction does not have all data
  EXPECT_EQ(completionSlots[0].getTailSlots()[0].get(), nullptr);

  EXPECT_CALL(*loadUop, execute()).Times(1);

  loadUop->setDataPending(0);

  // Tick the queue to complete the load
  queue.tick();

  EXPECT_EQ(completionSlots[0].getTailSlots()[0].get(), loadUop);
}

// Tests that a queue can perform a load with no addresses
TEST_P(LoadStoreQueueTest, LoadWithNoAddresses) {
  loadUop->setSequenceId(1);
  auto queue = getQueue();

  span<const memory::MemoryAccessTarget> emptyAddressesSpan = {};

  EXPECT_CALL(*loadUop, getGeneratedAddresses())
      .Times(AtLeast(1))
      .WillRepeatedly(Return(emptyAddressesSpan));

  // Check that a read request isn't made to the memory interface but the load
  // completes in the LSQ
  EXPECT_CALL(*mmu, requestRead(loadUopPtr)).Times(0);
  EXPECT_CALL(*loadUop, execute()).Times(1);

  queue.addLoad(loadUopPtr);
  queue.startLoad(loadUopPtr);

  // Tick the queue to complete the load
  queue.tick();

  EXPECT_EQ(completionSlots[0].getTailSlots()[0].get(), loadUop);
}

// Tests that a queue can commit a load
TEST_P(LoadStoreQueueTest, CommitLoad) {
  auto queue = getQueue();
  auto initialLoadSpace = queue.getLoadQueueSpace();

  queue.addLoad(loadUopPtr);
  queue.startLoad(loadUopPtr);

  queue.commitLoad(loadUopPtr);

  // Check that the load has left the queue
  EXPECT_EQ(queue.getLoadQueueSpace(), initialLoadSpace);
}

// Tests that a load whose every target is forwarded from an older store is not
// sent to memory, and completes when the store commits
TEST_P(LoadStoreQueueTest, FullyForwardedLoadNotSentToMemory) {
  auto queue = getQueue();

  storeUop->setSequenceId(0);
  storeUop->setInstructionId(0);
  loadUop->setSequenceId(1);
  loadUop->setInstructionId(1);

  // The load reads exactly the bytes the store writes
  std::vector<memory::MemoryAccessTarget> sameAddresses = {{1, 1}};
  span<const memory::MemoryAccessTarget> sameAddressesSpan = {
      sameAddresses.data(), sameAddresses.size()};
  ON_CALL(*storeUop, getGeneratedAddresses())
      .WillByDefault(Return(sameAddressesSpan));
  ON_CALL(*loadUop, getGeneratedAddresses())
      .WillByDefault(Return(sameAddressesSpan));

  loadUop->delegateExecute();
  loadUop->delegateSupplyData();

  queue.addStore(storeUopPtr);
  queue.addLoad(loadUopPtr);
  queue.supplyStoreData(storeUopPtr);
  queue.startLoad(loadUopPtr);

  // Nothing is left to request from memory
  EXPECT_CALL(*mmu, requestRead(_)).Times(0);
  EXPECT_CALL(*loadUop, execute()).Times(0);
  queue.tick();
  EXPECT_EQ(completionSlots[0].getTailSlots()[0], nullptr);

  // The store's commit forwards the data and completes the load
  EXPECT_CALL(*loadUop, execute()).Times(1);
  queue.commitStore(storeUopPtr);
  queue.tick();
  EXPECT_EQ(completionSlots[0].getTailSlots()[0].get(), loadUop);
}

// Tests that a load which raises an exception when executed is passed to the
// exception handler rather than to writeback
TEST_P(LoadStoreQueueTest, LoadException) {
  auto queue = getQueue();
  loadUop->setSequenceId(1);

  queue.addLoad(loadUopPtr);
  queue.startLoad(loadUopPtr);

  EXPECT_CALL(*mmu, requestRead(loadUopPtr)).Times(1);
  queue.tick();
  EXPECT_TRUE(raisedExceptions.empty());

  // The MMU supplies the data, and executing the load raises an exception
  loadUop->setDataPending(0);
  loadUop->setExceptionEncountered(true);
  EXPECT_CALL(*loadUop, execute()).Times(1);
  queue.tick();

  ASSERT_EQ(raisedExceptions.size(), 1);
  EXPECT_EQ(raisedExceptions[0].get(), loadUop);
  EXPECT_EQ(completionSlots[0].getTailSlots()[0], nullptr);
}

// Tests that a queue can perform a store
TEST_P(LoadStoreQueueTest, Store) {
  auto queue = getQueue();
  auto initialStoreSpace = queue.getStoreQueueSpace();

  // Set store instruction attributes
  storeUop->setSequenceId(1);
  storeUop->setInstructionId(1);

  EXPECT_CALL(*storeUop, getGeneratedAddresses())
      .Times(AtLeast(1))
      .WillRepeatedly(Return(addressesSpan));
  EXPECT_CALL(*storeUop, getData())
      .Times(AtLeast(1))
      .WillRepeatedly(Return(dataSpan));

  queue.addStore(storeUopPtr);
  queue.supplyStoreData(storeUopPtr);

  // Check that a write request is sent to the memory interface
  EXPECT_CALL(
      *mmu, requestWrite(storeUopPtr, Truly([&](span<const RegisterValue> d) {
                           return d.size() == 1 &&
                                  d[0].get<uint8_t>() == data[0].get<uint8_t>();
                         })))
      .Times(1);

  queue.commitStore(storeUopPtr);
  // Tick the queue to complete the store
  queue.tick();

  // Check the store was removed
  EXPECT_EQ(queue.getStoreQueueSpace(), initialStoreSpace);
}

TEST_P(LoadStoreQueueTest, StoreNoAddresses) {
  auto queue = getQueue();
  auto initialStoreSpace = queue.getStoreQueueSpace();

  // Set store instruction attributes
  storeUop->setSequenceId(1);
  storeUop->setInstructionId(1);

  EXPECT_CALL(*storeUop, getGeneratedAddresses())
      .Times(AtLeast(1))
      .WillRepeatedly(Return(span<const memory::MemoryAccessTarget>{}));
  EXPECT_CALL(*storeUop, getData()).Times(0);

  // A store with no addresses must not be sent to the MMU
  EXPECT_CALL(*mmu, requestWrite(_, _)).Times(0);

  queue.addStore(storeUopPtr);
  EXPECT_EQ(queue.getStoreQueueSpace(), initialStoreSpace - 1);
  EXPECT_EQ(queue.commitStore(storeUopPtr), false);
  EXPECT_EQ(queue.getStoreQueueSpace(), initialStoreSpace);
}

// Tests that a queue can perform a load-store operation
TEST_P(LoadStoreQueueTest, LoadStore) {
  auto queue = getQueue();
  auto initialLoadSpace = queue.getLoadQueueSpace();
  auto initialStoreSpace = queue.getStoreQueueSpace();

  // Set load-store instruction attributes
  loadStoreUop->setSequenceId(1);
  loadStoreUop->setInstructionId(1);

  EXPECT_CALL(*loadStoreUop, isLoad())
      .Times(AtLeast(1))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(*loadStoreUop, isStoreData())
      .Times(AtLeast(1))
      .WillRepeatedly(Return(true));

  EXPECT_CALL(*loadStoreUop, getGeneratedAddresses())
      .Times(AtLeast(1))
      .WillRepeatedly(Return(addressesSpan));
  EXPECT_CALL(*loadStoreUop, getData())
      .Times(AtLeast(1))
      .WillRepeatedly(Return(dataSpan));

  // Register load-store operation and start load portion
  queue.addLoad(loadStoreUopPtr);
  queue.addStore(loadStoreUopPtr);
  queue.startLoad(loadStoreUopPtr);

  // Check that a read request is made to the memory interface
  EXPECT_CALL(*mmu, requestRead(loadStoreUopPtr)).Times(1);

  EXPECT_CALL(*loadStoreUop, execute()).Times(0);

  queue.tick();

  loadStoreUop->setDataPending(0);

  // Check that the load-store is committed after the store data is supplied
  EXPECT_CALL(*loadStoreUop, execute()).Times(1);

  queue.tick();

  // Tick the queue to complete the load portion of the load-store
  queue.tick();
  EXPECT_EQ(completionSlots[0].getTailSlots()[0].get(), loadStoreUop);

  // Check that a write request is sent to the memory interface
  EXPECT_CALL(
      *mmu,
      requestWrite(loadStoreUopPtr, Truly([&](span<const RegisterValue> d) {
                     return d.size() == 1 &&
                            d[0].get<uint8_t>() == data[0].get<uint8_t>();
                   })))
      .Times(1);

  // Commit both potions of the load-store; the write is sent on the next tick
  queue.commitLoad(loadStoreUopPtr);
  queue.commitStore(loadStoreUopPtr);
  queue.tick();

  // Check the load-store was removed
  EXPECT_EQ(queue.getLoadQueueSpace(), initialLoadSpace);
  EXPECT_EQ(queue.getStoreQueueSpace(), initialStoreSpace);
}

// Tests that committing a store will correctly detect a direct memory order
// violation
TEST_P(LoadStoreQueueTest, Violation) {
  auto queue = getQueue();

  EXPECT_CALL(*storeUop, getGeneratedAddresses()).Times(AtLeast(1));
  EXPECT_CALL(*storeUop, getData()).Times(AtLeast(1));

  EXPECT_CALL(*loadUop, getGeneratedAddresses()).Times(AtLeast(1));

  // Set the store operation to come before the load in the program order
  storeUop->setSequenceId(0);
  loadUop->setSequenceId(1);

  // First start the load operation before the store to avoid any reordering
  // confliction detection
  queue.addLoad(loadUopPtr);
  queue.startLoad(loadUopPtr);
  loadUop->setExecuted(true);
  loadUop->setCommitReady();

  // Complete a store operation that conflicts with the active load
  queue.addStore(storeUopPtr);
  queue.supplyStoreData(storeUopPtr);
  storeUop->setCommitReady();

  // Expect a violation to be detected
  bool violation = queue.commitStore(storeUopPtr);

  EXPECT_EQ(violation, true);
  EXPECT_EQ(queue.getViolatingLoad(), loadUopPtr);
}

// Tests that committing a store correctly detects a memory order violation
// caused by overlapping (but not matching) memory regions
TEST_P(LoadStoreQueueTest, ViolationOverlap) {
  auto queue = getQueue();

  // The store will write the byte `0x01` at addresses 0 and 1
  std::vector<memory::MemoryAccessTarget> storeAddresses = {{0, 2}};
  std::vector<RegisterValue> storeData = {static_cast<uint16_t>(0x0101)};

  span<const memory::MemoryAccessTarget> storeAddressesSpan = {
      storeAddresses.data(), storeAddresses.size()};
  span<const RegisterValue> storeDataSpan = {storeData.data(),
                                             storeData.size()};

  // The load will read two bytes, at addresses 1 and 2; this will overlap with
  // the written data at address 1
  std::vector<memory::MemoryAccessTarget> loadAddresses = {{1, 2}};
  span<const memory::MemoryAccessTarget> loadAddressesSpan = {
      loadAddresses.data(), loadAddresses.size()};

  EXPECT_CALL(*storeUop, getGeneratedAddresses())
      .Times(AtLeast(1))
      .WillRepeatedly(Return(storeAddressesSpan));
  EXPECT_CALL(*storeUop, getData())
      .Times(AtLeast(1))
      .WillRepeatedly(Return(storeDataSpan));

  EXPECT_CALL(*loadUop, getGeneratedAddresses())
      .Times(AtLeast(1))
      .WillRepeatedly(Return(loadAddressesSpan));

  // Execute a load-after-store sequence
  bool violation = executeRAWSequence(queue);

  EXPECT_EQ(violation, true);
  EXPECT_EQ(queue.getViolatingLoad(), loadUopPtr);
}

// Tests that the store queue will not claim a violation for an independent load
TEST_P(LoadStoreQueueTest, NoViolation) {
  auto queue = getQueue();

  // A different address to the one being stored to
  std::vector<memory::MemoryAccessTarget> loadAddresses = {{1, 1}};
  span<const memory::MemoryAccessTarget> loadAddressesSpan = {
      loadAddresses.data(), loadAddresses.size()};

  EXPECT_CALL(*loadUop, getGeneratedAddresses())
      .Times(AtLeast(1))
      .WillRepeatedly(Return(loadAddressesSpan));

  // Execute a load-after-store sequence
  bool violation = executeRAWSequence(queue);

  // No violation should have occurred, as the addresses are different
  EXPECT_EQ(violation, false);
}

// Test that a flushed load currently in a state of reordering confliction is
// correctly removed
TEST_P(LoadStoreQueueTest, FlushDuringConfliction) {
  auto queue = getQueue();

  storeUop->setSequenceId(0);
  loadUop->setSequenceId(1);
  loadUop->setFlushed();
  loadUop2->setSequenceId(2);
  loadUop2->setFlushed();

  // Set store addresses and data
  std::vector<memory::MemoryAccessTarget> storeAddresses = {{1, 1}, {2, 1}};
  span<const memory::MemoryAccessTarget> storeAddressesSpan = {
      storeAddresses.data(), storeAddresses.size()};
  std::vector<RegisterValue> storeData = {static_cast<uint8_t>(0x01),
                                          static_cast<uint8_t>(0x10)};
  span<const RegisterValue> storeDataSpan = {storeData.data(),
                                             storeData.size()};
  EXPECT_CALL(*storeUop, getGeneratedAddresses())
      .Times(AtLeast(1))
      .WillRepeatedly(Return(storeAddressesSpan));
  EXPECT_CALL(*storeUop, getData())
      .Times(AtLeast(1))
      .WillRepeatedly(Return(storeDataSpan));

  // Set load address which overlaps on first store address
  std::vector<memory::MemoryAccessTarget> loadAddresses = {{1, 1}};
  span<const memory::MemoryAccessTarget> loadAddressesSpan = {
      loadAddresses.data(), loadAddresses.size()};
  EXPECT_CALL(*loadUop, getGeneratedAddresses())
      .Times(AtLeast(1))
      .WillRepeatedly(Return(loadAddressesSpan));

  // Set load address which overlaps on second store address
  std::vector<memory::MemoryAccessTarget> loadAddresses2 = {{2, 1}};
  span<const memory::MemoryAccessTarget> loadAddressesSpan2 = {
      loadAddresses2.data(), loadAddresses2.size()};
  EXPECT_CALL(*loadUop2, getGeneratedAddresses())
      .Times(AtLeast(1))
      .WillRepeatedly(Return(loadAddressesSpan2));

  queue.addStore(storeUopPtr);
  queue.addLoad(loadUopPtr);
  queue.addLoad(loadUopPtr2);

  queue.startLoad(loadUopPtr);
  loadUop->setExecuted(true);
  loadUop->setCommitReady();
  queue.startLoad(loadUopPtr2);
  loadUop2->setExecuted(true);
  loadUop2->setCommitReady();
  queue.purgeFlushed();

  queue.supplyStoreData(storeUopPtr);
  bool violation = queue.commitStore(storeUopPtr);

  // No violation should have occurred, as the loads have been flushed
  EXPECT_EQ(violation, false);

  // No read requests as loads have been flushed
  EXPECT_CALL(*mmu, requestRead(_)).Times(0);

  queue.tick();
}

// Test that a load access exactly conflicting on a store access (matching
// address and access size no larger) gets its data supplied when the store
// commits
TEST_P(LoadStoreQueueTest, SupplyDataToConfliction) {
  auto queue = getQueue();

  // Set instruction attributes
  storeUop->setSequenceId(0);
  storeUop->setInstructionId(0);
  loadUop->setSequenceId(1);
  loadUop->setInstructionId(1);
  loadUop->delegateExecute();
  loadUop->delegateSupplyData();
  loadUop->setDataPending(3);

  std::vector<memory::MemoryAccessTarget> storeAddresses = {{1, 1}, {2, 1}};
  span<const memory::MemoryAccessTarget> storeAddressesSpan = {
      storeAddresses.data(), storeAddresses.size()};
  std::vector<RegisterValue> storeData = {static_cast<uint8_t>(0x01),
                                          static_cast<uint8_t>(0x10)};
  span<const RegisterValue> storeDataSpan = {storeData.data(),
                                             storeData.size()};
  EXPECT_CALL(*storeUop, getGeneratedAddresses())
      .Times(AtLeast(1))
      .WillRepeatedly(Return(storeAddressesSpan));
  EXPECT_CALL(*storeUop, getData())
      .Times(AtLeast(1))
      .WillRepeatedly(Return(storeDataSpan));

  // Set load addresses which exactly and partially overlaps on first and second
  // store addresses respectively
  std::vector<memory::MemoryAccessTarget> loadAddresses = {
      {1, 1}, {2, 2}, {3, 1}};
  span<const memory::MemoryAccessTarget> loadAddressesSpan = {
      loadAddresses.data(), loadAddresses.size()};
  EXPECT_CALL(*loadUop, getGeneratedAddresses())
      .Times(AtLeast(1))
      .WillRepeatedly(Return(loadAddressesSpan));

  // Add instructions to LSQ
  queue.addStore(storeUopPtr);
  queue.addLoad(loadUopPtr);

  // Supply store data so the store can commit
  queue.supplyStoreData(storeUopPtr);

  // Start the load so the confliction can be registered
  queue.startLoad(loadUopPtr);

  // The load waits for the store's data, so it isn't sent to memory yet
  EXPECT_CALL(*loadUop, execute()).Times(0);
  EXPECT_CALL(*mmu, requestRead(_)).Times(0);
  queue.tick();

  // The one access which does exactly conflict with a store access should get
  // its data supplied on the store's commitment
  EXPECT_CALL(*loadUop,
              supplyData(loadAddresses[0].vaddr,
                         Property(&RegisterValue::get<uint8_t>, storeData[0])))
      .Times(1);
  EXPECT_EQ(queue.commitStore(storeUopPtr), false);

  // The load still needs its other two targets, so it is now sent to memory
  EXPECT_CALL(*mmu, requestRead(loadUopPtr)).Times(1);
  queue.tick();
  EXPECT_EQ(completionSlots[0].getTailSlots()[0], nullptr);

  // The MMU fills the remaining targets and the load completes, once
  loadUop->setDataPending(0);
  EXPECT_CALL(*loadUop, execute()).Times(1);
  queue.tick();
  EXPECT_EQ(completionSlots[0].getTailSlots()[0].get(), loadUop);
  completionSlots[0].getTailSlots()[0] = nullptr;

  queue.tick();
  EXPECT_EQ(completionSlots[0].getTailSlots()[0], nullptr);
}

// Tests that a load waiting on forwards from two older stores is only sent to
// memory once both stores have committed, and then completes once
TEST_P(LoadStoreQueueTest, LoadWaitsForAllForwards) {
  auto queue = getQueue();

  storeUop->setSequenceId(0);
  storeUop->setInstructionId(0);
  storeUop2->setSequenceId(1);
  storeUop2->setInstructionId(1);
  loadUop->setSequenceId(2);
  loadUop->setInstructionId(2);

  // Each store writes one byte the load reads
  std::vector<memory::MemoryAccessTarget> storeAddresses = {{1, 1}};
  span<const memory::MemoryAccessTarget> storeAddressesSpan = {
      storeAddresses.data(), storeAddresses.size()};
  std::vector<RegisterValue> storeData = {static_cast<uint8_t>(0x01)};
  span<const RegisterValue> storeDataSpan = {storeData.data(),
                                             storeData.size()};
  ON_CALL(*storeUop, getGeneratedAddresses())
      .WillByDefault(Return(storeAddressesSpan));
  ON_CALL(*storeUop, getData()).WillByDefault(Return(storeDataSpan));

  std::vector<memory::MemoryAccessTarget> storeAddresses2 = {{2, 1}};
  span<const memory::MemoryAccessTarget> storeAddressesSpan2 = {
      storeAddresses2.data(), storeAddresses2.size()};
  std::vector<RegisterValue> storeData2 = {static_cast<uint8_t>(0x10)};
  span<const RegisterValue> storeDataSpan2 = {storeData2.data(),
                                              storeData2.size()};
  ON_CALL(*storeUop2, isStoreAddress()).WillByDefault(Return(true));
  ON_CALL(*storeUop2, isStoreData()).WillByDefault(Return(true));
  ON_CALL(*storeUop2, getGeneratedAddresses())
      .WillByDefault(Return(storeAddressesSpan2));
  ON_CALL(*storeUop2, getData()).WillByDefault(Return(storeDataSpan2));

  // {1, 1} and {2, 1} are forwarded, {3, 1} must come from memory
  std::vector<memory::MemoryAccessTarget> loadAddresses = {
      {1, 1}, {2, 1}, {3, 1}};
  span<const memory::MemoryAccessTarget> loadAddressesSpan = {
      loadAddresses.data(), loadAddresses.size()};
  ON_CALL(*loadUop, getGeneratedAddresses())
      .WillByDefault(Return(loadAddressesSpan));

  loadUop->delegateExecute();
  loadUop->delegateSupplyData();
  loadUop->setDataPending(3);

  queue.addStore(storeUopPtr);
  queue.addStore(storeUopPtr2);
  queue.addLoad(loadUopPtr);
  queue.supplyStoreData(storeUopPtr);
  queue.supplyStoreData(storeUopPtr2);
  queue.startLoad(loadUopPtr);

  // Not sent while either forward is outstanding
  EXPECT_CALL(*mmu, requestRead(_)).Times(0);
  EXPECT_CALL(*loadUop, execute()).Times(0);
  queue.tick();

  EXPECT_CALL(*loadUop,
              supplyData(1, Property(&RegisterValue::get<uint8_t>, 0x01)))
      .Times(1);
  queue.commitStore(storeUopPtr);
  queue.tick();

  // The second forward releases the load, which requests its last target
  EXPECT_CALL(*loadUop,
              supplyData(2, Property(&RegisterValue::get<uint8_t>, 0x10)))
      .Times(1);
  queue.commitStore(storeUopPtr2);
  EXPECT_CALL(*mmu, requestRead(loadUopPtr)).Times(1);
  queue.tick();
  EXPECT_EQ(completionSlots[0].getTailSlots()[0], nullptr);

  // The MMU fills it and the load completes
  loadUop->setDataPending(0);
  EXPECT_CALL(*loadUop, execute()).Times(1);
  queue.tick();
  EXPECT_EQ(completionSlots[0].getTailSlots()[0].get(), loadUop);
}

// If LIMIT is sent from the MMU, the load is retried at a later tick
TEST_P(LoadStoreQueueTest, LoadsRetriedOnLimit) {
  auto queue = getQueue();

  loadUop->setSequenceId(0);
  loadUop->setInstructionId(0);

  std::vector<memory::MemoryAccessTarget> loadAddresses = {{1, 1}, {2, 1}};
  span<const memory::MemoryAccessTarget> loadAddressesSpan = {
      loadAddresses.data(), loadAddresses.size()};
  ON_CALL(*loadUop, getGeneratedAddresses())
      .WillByDefault(Return(loadAddressesSpan));

  loadUop->delegateExecute();
  loadUop->setDataPending(2);

  queue.addLoad(loadUopPtr);
  queue.startLoad(loadUopPtr);

  EXPECT_CALL(*loadUop, execute()).Times(0);

  EXPECT_CALL(*mmu, requestRead(loadUopPtr))
      .Times(2)
      .WillRepeatedly(Return(memory::requestSuccess::LIMIT));

  queue.tick();
  queue.tick();

  EXPECT_CALL(*mmu, requestRead(loadUopPtr))
      .Times(1)
      .WillOnce(Return(memory::requestSuccess::SUCCESS));

  queue.tick();

  EXPECT_EQ(completionSlots[0].getTailSlots()[0], nullptr);

  loadUop->setDataPending(0);
  EXPECT_CALL(*loadUop, execute()).Times(1);
  queue.tick();
  EXPECT_EQ(completionSlots[0].getTailSlots()[0].get(), loadUop);
}

// Test that a load refused with LIMIT stops younger loads being sent
// that tick, and both are sent again after the limit is lifted
TEST_P(LoadStoreQueueTest, LimitStopsLaterLoads) {
  auto queue = getQueue();

  loadUop->setSequenceId(0);
  loadUop->setInstructionId(0);
  loadUop2->setSequenceId(1);
  loadUop2->setInstructionId(1);

  std::vector<memory::MemoryAccessTarget> loadAddresses = {{1, 1}, {2, 1}};
  span<const memory::MemoryAccessTarget> loadAddressesSpan = {
      loadAddresses.data(), loadAddresses.size()};
  ON_CALL(*loadUop, getGeneratedAddresses())
      .WillByDefault(Return(loadAddressesSpan));
  ON_CALL(*loadUop2, getGeneratedAddresses())
      .WillByDefault(Return(loadAddressesSpan));

  queue.addLoad(loadUopPtr);
  queue.addLoad(loadUopPtr2);

  queue.startLoad(loadUopPtr);
  queue.startLoad(loadUopPtr2);

  // First load refused with LIMIT, second load not sent
  EXPECT_CALL(*mmu, requestRead(loadUopPtr))
      .Times(1)
      .WillOnce(Return(memory::requestSuccess::LIMIT));
  EXPECT_CALL(*loadUop, execute()).Times(0);
  EXPECT_CALL(*mmu, requestRead(loadUopPtr2)).Times(0);
  EXPECT_CALL(*loadUop2, execute()).Times(0);

  queue.tick();

  EXPECT_EQ(completionSlots[0].getTailSlots()[0], nullptr);

  EXPECT_CALL(*mmu, requestRead(loadUopPtr))
      .Times(1)
      .WillOnce(Return(memory::requestSuccess::SUCCESS));
  EXPECT_CALL(*mmu, requestRead(loadUopPtr2))
      .Times(1)
      .WillOnce(Return(memory::requestSuccess::LIMIT));

  queue.tick();

  loadUop->setDataPending(0);
  EXPECT_CALL(*loadUop, execute()).Times(1);

  EXPECT_CALL(*mmu, requestRead(loadUopPtr2))
      .Times(1)
      .WillOnce(Return(memory::requestSuccess::SUCCESS));

  queue.tick();

  EXPECT_EQ(completionSlots[0].getTailSlots()[0].get(), loadUop);
  completionSlots[0].getTailSlots()[0] = nullptr;

  loadUop2->setDataPending(0);
  EXPECT_CALL(*loadUop2, execute()).Times(1);

  queue.tick();
  EXPECT_EQ(completionSlots[0].getTailSlots()[0].get(), loadUop2);
}

// Test that a load is skipped when the MMU returns TRANSLATION
// and a younger load is still completed in the same tick.
TEST_P(LoadStoreQueueTest, LoadSkippedWithTranslation) {
  auto queue = getQueue();

  loadUop->setSequenceId(0);
  loadUop->setInstructionId(0);
  loadUop2->setSequenceId(1);
  loadUop2->setInstructionId(1);

  std::vector<memory::MemoryAccessTarget> loadAddresses = {{1, 1}, {2, 1}};
  span<const memory::MemoryAccessTarget> loadAddressesSpan = {
      loadAddresses.data(), loadAddresses.size()};
  ON_CALL(*loadUop, getGeneratedAddresses())
      .WillByDefault(Return(loadAddressesSpan));
  ON_CALL(*loadUop2, getGeneratedAddresses())
      .WillByDefault(Return(loadAddressesSpan));

  queue.addLoad(loadUopPtr);
  queue.addLoad(loadUopPtr2);

  queue.startLoad(loadUopPtr);
  queue.startLoad(loadUopPtr2);

  // First load refused with TRANSLATION, second load still sent
  EXPECT_CALL(*mmu, requestRead(loadUopPtr))
      .Times(1)
      .WillOnce(Return(memory::requestSuccess::TRANSLATION));
  EXPECT_CALL(*loadUop, execute()).Times(0);
  EXPECT_CALL(*mmu, requestRead(loadUopPtr2))
      .Times(1)
      .WillOnce(Return(memory::requestSuccess::SUCCESS));
  loadUop2->setDataPending(0);
  EXPECT_CALL(*loadUop2, execute()).Times(1);

  queue.tick();

  EXPECT_EQ(completionSlots[0].getTailSlots()[0].get(), loadUop2);
  completionSlots[0].getTailSlots()[0] = nullptr;

  EXPECT_CALL(*mmu, requestRead(loadUopPtr))
      .Times(1)
      .WillOnce(Return(memory::requestSuccess::SUCCESS));

  queue.tick();

  EXPECT_EQ(completionSlots[0].getTailSlots()[0], nullptr);

  loadUop->setDataPending(0);
  EXPECT_CALL(*loadUop, execute()).Times(1);

  queue.tick();
  EXPECT_EQ(completionSlots[0].getTailSlots()[0].get(), loadUop);
}

// Test that a load waits for translation to complete
// before reattempting to get data from the MMU.
TEST_P(LoadStoreQueueTest, LoadWaitsForTranslation) {
  auto queue = getQueue();

  loadUop->setSequenceId(0);
  loadUop->setInstructionId(0);

  std::vector<memory::MemoryAccessTarget> loadAddresses = {{1, 1}, {2, 1}};
  span<const memory::MemoryAccessTarget> loadAddressesSpan = {
      loadAddresses.data(), loadAddresses.size()};
  ON_CALL(*loadUop, getGeneratedAddresses())
      .WillByDefault(Return(loadAddressesSpan));

  loadUop->setDataPending(2);
  EXPECT_CALL(*loadUop, execute()).Times(0);

  queue.addLoad(loadUopPtr);
  queue.startLoad(loadUopPtr);

  EXPECT_CALL(*mmu, requestRead(loadUopPtr))
      .Times(1)
      .WillOnce(Invoke([](const std::shared_ptr<Instruction>& uop) {
        uop->setPendingTranslation(memory::pendingState::WAITING);
        return memory::requestSuccess::TRANSLATION;
      }));

  queue.tick();
  queue.tick();
  queue.tick();

  EXPECT_EQ(completionSlots[0].getTailSlots()[0], nullptr);

  loadUop->setPendingTranslation(memory::pendingState::COMPLETE);
  EXPECT_CALL(*mmu, requestRead(loadUopPtr))
      .Times(1)
      .WillOnce(Return(memory::requestSuccess::SUCCESS));

  queue.tick();

  EXPECT_EQ(completionSlots[0].getTailSlots()[0], nullptr);

  loadUop->setDataPending(0);
  EXPECT_CALL(*loadUop, execute).Times(1);

  queue.tick();

  EXPECT_EQ(completionSlots[0].getTailSlots()[0].get(), loadUop);
}

// Tests that a load which overlaps a committing store but hasn't
// been sent yet is not a violation, as it will read the new value.
TEST_P(LoadStoreQueueTest, UnsentOverlappingLoadNonViolation) {
  auto queue = getQueue();

  storeUop->setSequenceId(0);
  storeUop->setInstructionId(0);
  loadUop->setSequenceId(1);
  loadUop->setInstructionId(1);

  std::vector<memory::MemoryAccessTarget> loadAddresses = {{1, 1}, {2, 1}};
  span<const memory::MemoryAccessTarget> loadAddressesSpan = {
      loadAddresses.data(), loadAddresses.size()};
  ON_CALL(*loadUop, getGeneratedAddresses())
      .WillByDefault(Return(loadAddressesSpan));

  // Overlaps both load target, but doesn't start at either
  // Niether are forwarded: the load is unsent
  std::vector<memory::MemoryAccessTarget> storeAddresses = {{0, 4}};
  span<const memory::MemoryAccessTarget> storeAddressesSpan = {
      storeAddresses.data(), storeAddresses.size()};
  ON_CALL(*storeUop, getGeneratedAddresses())
      .WillByDefault(Return(storeAddressesSpan));

  queue.addStore(storeUopPtr);
  queue.addLoad(loadUopPtr);

  queue.startLoad(loadUopPtr);

  queue.supplyStoreData(storeUopPtr);

  // No tick, so load not yet sent
  // Store should not be violating
  EXPECT_FALSE(queue.commitStore(storeUopPtr));
}

// Tests that a load which overlaps a committing store and has
// been sent is a violation.
TEST_P(LoadStoreQueueTest, SentOverlappingLoadViolation) {
  auto queue = getQueue();

  storeUop->setSequenceId(0);
  storeUop->setInstructionId(0);
  loadUop->setSequenceId(1);
  loadUop->setInstructionId(1);

  std::vector<memory::MemoryAccessTarget> loadAddresses = {{1, 1}, {2, 1}};
  span<const memory::MemoryAccessTarget> loadAddressesSpan = {
      loadAddresses.data(), loadAddresses.size()};
  ON_CALL(*loadUop, getGeneratedAddresses())
      .WillByDefault(Return(loadAddressesSpan));

  // Overlaps both load target, but doesn't start at either
  // Niether are forwarded: the load is sent
  std::vector<memory::MemoryAccessTarget> storeAddresses = {{0, 4}};
  span<const memory::MemoryAccessTarget> storeAddressesSpan = {
      storeAddresses.data(), storeAddresses.size()};
  ON_CALL(*storeUop, getGeneratedAddresses())
      .WillByDefault(Return(storeAddressesSpan));

  queue.addStore(storeUopPtr);
  queue.addLoad(loadUopPtr);
  loadUop->setDataPending(2);

  queue.startLoad(loadUopPtr);

  queue.supplyStoreData(storeUopPtr);

  queue.tick();

  // Tick, so load has been sent
  // Load should be violating
  EXPECT_TRUE(queue.commitStore(storeUopPtr));
  EXPECT_EQ(queue.getViolatingLoad(), loadUopPtr);
}

// Tests that an unsent load is still a violation if an overlapping target
// already holds data forwarded from an older store, which a younger store then
// overwrites (requestRead won't re-read a target that has data)
TEST_P(LoadStoreQueueTest, UnsentLoadWithForwardedTargetViolation) {
  auto queue = getQueue();

  storeUop->setSequenceId(0);
  storeUop->setInstructionId(0);
  storeUop2->setSequenceId(1);
  storeUop2->setInstructionId(1);
  loadUop->setSequenceId(2);
  loadUop->setInstructionId(2);

  std::vector<memory::MemoryAccessTarget> loadAddresses = {{1, 1}, {2, 1}};
  span<const memory::MemoryAccessTarget> loadAddressesSpan = {
      loadAddresses.data(), loadAddresses.size()};
  ON_CALL(*loadUop, getGeneratedAddresses())
      .WillByDefault(Return(loadAddressesSpan));

  // The older store writes exactly the load's first target, so forwards to it
  std::vector<memory::MemoryAccessTarget> storeAddresses = {{1, 1}};
  span<const memory::MemoryAccessTarget> storeAddressesSpan = {
      storeAddresses.data(), storeAddresses.size()};
  ON_CALL(*storeUop, getGeneratedAddresses())
      .WillByDefault(Return(storeAddressesSpan));

  // The younger store covers bytes 0-3: it overwrites the forwarded byte, but
  // doesn't start at a load address, so it isn't matched for forwarding
  std::vector<memory::MemoryAccessTarget> storeAddresses2 = {{0, 4}};
  span<const memory::MemoryAccessTarget> storeAddressesSpan2 = {
      storeAddresses2.data(), storeAddresses2.size()};
  std::vector<RegisterValue> storeData2 = {static_cast<uint32_t>(0)};
  span<const RegisterValue> storeDataSpan2 = {storeData2.data(),
                                              storeData2.size()};
  ON_CALL(*storeUop2, isStoreAddress()).WillByDefault(Return(true));
  ON_CALL(*storeUop2, isStoreData()).WillByDefault(Return(true));
  ON_CALL(*storeUop2, getGeneratedAddresses())
      .WillByDefault(Return(storeAddressesSpan2));
  ON_CALL(*storeUop2, getData()).WillByDefault(Return(storeDataSpan2));

  loadUop->setDataPending(2);

  queue.addStore(storeUopPtr);
  queue.addStore(storeUopPtr2);
  queue.addLoad(loadUopPtr);
  queue.supplyStoreData(storeUopPtr);
  queue.supplyStoreData(storeUopPtr2);
  queue.startLoad(loadUopPtr);

  // The older store forwards to the load: not a violation. The load now has
  // its first target (the mock's supplyData doesn't record it, so say so)
  EXPECT_FALSE(queue.commitStore(storeUopPtr));
  ON_CALL(*loadUop, hasData(0)).WillByDefault(Return(true));

  // No tick, so the load hasn't been sent, but its first target holds the
  // older store's value, which the younger store overwrites: a violation
  EXPECT_TRUE(queue.commitStore(storeUopPtr2));
  EXPECT_EQ(queue.getViolatingLoad(), loadUopPtr);
}

// Tests that a committed store keeps its queue slot until the MMU accepts its
// write
TEST_P(LoadStoreQueueTest, StoreSpaceHeldUntilWriteAccepted) {
  auto queue = getQueue();
  auto initialStoreSpace = queue.getStoreQueueSpace();
  auto initialLoadSpace = queue.getLoadQueueSpace();
  auto initialTotalSpace = queue.getTotalSpace();

  storeUop->setSequenceId(0);
  storeUop->setInstructionId(0);
  queue.addStore(storeUopPtr);
  queue.supplyStoreData(storeUopPtr);
  queue.commitStore(storeUopPtr);

  // The MMU refuses the write, so the slot is still in use
  EXPECT_CALL(*mmu, requestWrite(storeUopPtr, _))
      .WillOnce(Return(memory::requestSuccess::LIMIT))
      .WillOnce(Return(memory::requestSuccess::SUCCESS));
  queue.tick();
  EXPECT_TRUE(queue.hasPendingWrites());
  EXPECT_EQ(queue.getStoreQueueSpace(), initialStoreSpace - 1);
  EXPECT_EQ(queue.getTotalSpace(), initialTotalSpace - 1);
  // In a combined queue, loads share the slots
  EXPECT_EQ(queue.getLoadQueueSpace(),
            GetParam() ? initialLoadSpace - 1 : initialLoadSpace);

  // Once the write is accepted, the slot is freed
  queue.tick();
  EXPECT_FALSE(queue.hasPendingWrites());
  EXPECT_EQ(queue.getStoreQueueSpace(), initialStoreSpace);
  EXPECT_EQ(queue.getLoadQueueSpace(), initialLoadSpace);
  EXPECT_EQ(queue.getTotalSpace(), initialTotalSpace);
}

// Tests that pending writes are sent in program order: a refused write blocks
// younger writes until it is accepted
TEST_P(LoadStoreQueueTest, WritesSentInOrder) {
  auto queue = getQueue();

  storeUop->setSequenceId(0);
  storeUop->setInstructionId(0);
  storeUop2->setSequenceId(1);
  storeUop2->setInstructionId(1);
  ON_CALL(*storeUop2, isStoreAddress()).WillByDefault(Return(true));
  ON_CALL(*storeUop2, isStoreData()).WillByDefault(Return(true));
  ON_CALL(*storeUop2, getGeneratedAddresses())
      .WillByDefault(Return(addressesSpan));
  ON_CALL(*storeUop2, getData()).WillByDefault(Return(dataSpan));

  queue.addStore(storeUopPtr);
  queue.addStore(storeUopPtr2);
  queue.supplyStoreData(storeUopPtr);
  queue.supplyStoreData(storeUopPtr2);
  queue.commitStore(storeUopPtr);
  queue.commitStore(storeUopPtr2);

  // The older write is refused, so the younger one isn't tried this tick
  EXPECT_CALL(*mmu, requestWrite(storeUopPtr, _))
      .WillOnce(Return(memory::requestSuccess::LIMIT));
  EXPECT_CALL(*mmu, requestWrite(storeUopPtr2, _)).Times(0);
  queue.tick();

  // Next tick both are sent, oldest first
  {
    ::testing::InSequence seq;
    EXPECT_CALL(*mmu, requestWrite(storeUopPtr, _))
        .WillOnce(Return(memory::requestSuccess::SUCCESS));
    EXPECT_CALL(*mmu, requestWrite(storeUopPtr2, _))
        .WillOnce(Return(memory::requestSuccess::SUCCESS));
  }
  queue.tick();
}

// Tests that a write refused for a pending translation is not sent again
// until the translation completes
TEST_P(LoadStoreQueueTest, WaitingWriteNotResent) {
  auto queue = getQueue();
  auto initialStoreSpace = queue.getStoreQueueSpace();

  storeUop->setSequenceId(0);
  storeUop->setInstructionId(0);

  queue.addStore(storeUopPtr);
  queue.supplyStoreData(storeUopPtr);
  queue.commitStore(storeUopPtr);

  // The MMU starts a page-table walk: it marks the store WAITING and refuses it
  EXPECT_CALL(*mmu, requestWrite(storeUopPtr, _))
      .Times(1)
      .WillOnce([](const std::shared_ptr<Instruction>& uop,
                   span<const RegisterValue>) {
        uop->setPendingTranslation(memory::pendingState::WAITING);
        return memory::requestSuccess::TRANSLATION;
      });
  queue.tick();

  // Not sent again while the walk is in progress (any call here over-saturates
  // the expectation above)
  queue.tick();
  queue.tick();
  EXPECT_EQ(queue.getStoreQueueSpace(), initialStoreSpace - 1);

  // The walk completes, as supplyDelayedTranslation would signal, and the
  // write is sent on the next tick
  storeUop->setPendingTranslation(memory::pendingState::COMPLETE);
  EXPECT_CALL(*mmu, requestWrite(storeUopPtr, _))
      .WillOnce(Return(memory::requestSuccess::SUCCESS));
  queue.tick();
  EXPECT_EQ(queue.getStoreQueueSpace(), initialStoreSpace);
}

// Tests that no new loads are sent while a committed store's write is pending,
// and that they are sent on the tick the write is accepted
TEST_P(LoadStoreQueueTest, LoadsHeldBehindPendingWrite) {
  auto queue = getQueue();

  storeUop->setSequenceId(0);
  storeUop->setInstructionId(0);
  loadUop->setSequenceId(1);
  loadUop->setInstructionId(1);

  // The store commits before the load starts, so the load (same address) isn't
  // forwarded to and must read the stored value from memory
  queue.addStore(storeUopPtr);
  queue.supplyStoreData(storeUopPtr);
  queue.commitStore(storeUopPtr);
  queue.addLoad(loadUopPtr);
  queue.startLoad(loadUopPtr);

  // The write is refused, so the load, although due, is held back
  EXPECT_CALL(*mmu, requestWrite(storeUopPtr, _))
      .Times(1)
      .WillOnce(Return(memory::requestSuccess::LIMIT));
  EXPECT_CALL(*mmu, requestRead(_)).Times(0);
  queue.tick();

  // The write is accepted, and the load is sent on the same tick
  EXPECT_CALL(*mmu, requestWrite(storeUopPtr, _))
      .Times(1)
      .WillOnce(Return(memory::requestSuccess::SUCCESS));
  EXPECT_CALL(*mmu, requestRead(loadUopPtr))
      .Times(1)
      .WillOnce(Return(memory::requestSuccess::SUCCESS));
  queue.tick();
}

// Tests that a flush doesn't discard pending writes: those stores have
// committed, so their writes must still reach memory
TEST_P(LoadStoreQueueTest, PurgeKeepsPendingWrites) {
  auto queue = getQueue();
  auto initialStoreSpace = queue.getStoreQueueSpace();

  storeUop->setSequenceId(0);
  storeUop->setInstructionId(0);
  storeUop2->setSequenceId(1);
  storeUop2->setInstructionId(1);

  queue.addStore(storeUopPtr);
  queue.supplyStoreData(storeUopPtr);
  queue.commitStore(storeUopPtr);

  // The committed store's write is refused, so it stays pending
  EXPECT_CALL(*mmu, requestWrite(storeUopPtr, _))
      .WillOnce(Return(memory::requestSuccess::LIMIT));
  queue.tick();

  // A younger, uncommitted store is flushed
  queue.addStore(storeUopPtr2);
  storeUop2->setFlushed();
  queue.purgeFlushed();

  // Only the flushed store's slot is freed; the pending write keeps its own
  EXPECT_EQ(queue.getStoreQueueSpace(), initialStoreSpace - 1);

  // The pending write is still sent
  EXPECT_CALL(*mmu, requestWrite(storeUopPtr, _))
      .WillOnce(Return(memory::requestSuccess::SUCCESS));
  queue.tick();
  EXPECT_EQ(queue.getStoreQueueSpace(), initialStoreSpace);
}

// Tests that a load flushed after completing, but before reaching a completion
// slot, is not written back
TEST_P(LoadStoreQueueTest, FlushedCompletedLoadNotWrittenBack) {
  auto queue = getQueue();
  loadUop->setSequenceId(1);

  // A load with no addresses completes in startLoad
  span<const memory::MemoryAccessTarget> emptyAddressesSpan = {};
  ON_CALL(*loadUop, getGeneratedAddresses())
      .WillByDefault(Return(emptyAddressesSpan));
  queue.addLoad(loadUopPtr);
  queue.startLoad(loadUopPtr);

  // It is flushed before the LSQ ticks
  loadUop->setFlushed();
  queue.purgeFlushed();

  EXPECT_CALL(forwardOperandsHandler, forwardOperands(_, _)).Times(0);
  queue.tick();
  EXPECT_EQ(completionSlots[0].getTailSlots()[0], nullptr);
}

// Tests that a completed load's results are forwarded to dependent
// instructions when it is written back
TEST_P(LoadStoreQueueTest, CompletedLoadForwardsResults) {
  auto queue = getQueue();
  loadUop->setSequenceId(1);

  span<const memory::MemoryAccessTarget> emptyAddressesSpan = {};
  ON_CALL(*loadUop, getGeneratedAddresses())
      .WillByDefault(Return(emptyAddressesSpan));

  // Forwarded on writeback, not when the load completes
  EXPECT_CALL(forwardOperandsHandler, forwardOperands(_, _)).Times(0);
  queue.addLoad(loadUopPtr);
  queue.startLoad(loadUopPtr);

  EXPECT_CALL(forwardOperandsHandler, forwardOperands(_, _)).Times(1);
  queue.tick();
  EXPECT_EQ(completionSlots[0].getTailSlots()[0].get(), loadUop);
}

// Tests that loads completing together are written back one per completion
// slot per tick, oldest first
TEST_P(LoadStoreQueueTest, CompletedLoadsLimitedByCompletionSlots) {
  auto queue = getQueue();
  loadUop->setSequenceId(1);
  loadUop2->setSequenceId(2);

  span<const memory::MemoryAccessTarget> emptyAddressesSpan = {};
  ON_CALL(*loadUop, getGeneratedAddresses())
      .WillByDefault(Return(emptyAddressesSpan));
  ON_CALL(*loadUop2, getGeneratedAddresses())
      .WillByDefault(Return(emptyAddressesSpan));

  // Both complete in startLoad, but there is only one completion slot
  queue.addLoad(loadUopPtr);
  queue.addLoad(loadUopPtr2);
  queue.startLoad(loadUopPtr);
  queue.startLoad(loadUopPtr2);

  queue.tick();
  EXPECT_EQ(completionSlots[0].getTailSlots()[0].get(), loadUop);
  completionSlots[0].getTailSlots()[0] = nullptr;

  queue.tick();
  EXPECT_EQ(completionSlots[0].getTailSlots()[0].get(), loadUop2);
}

// Tests that a violation reported for one store isn't reported again for the
// next store
TEST_P(LoadStoreQueueTest, ViolationClearedForNextStore) {
  auto queue = getQueue();

  // The first store violates (see executeRAWSequence)
  ASSERT_TRUE(executeRAWSequence(queue));

  // The second store writes elsewhere, so doesn't
  storeUop2->setSequenceId(2);
  storeUop2->setInstructionId(2);
  std::vector<memory::MemoryAccessTarget> otherAddresses = {{8, 1}};
  span<const memory::MemoryAccessTarget> otherAddressesSpan = {
      otherAddresses.data(), otherAddresses.size()};
  ON_CALL(*storeUop2, isStoreAddress()).WillByDefault(Return(true));
  ON_CALL(*storeUop2, isStoreData()).WillByDefault(Return(true));
  ON_CALL(*storeUop2, getGeneratedAddresses())
      .WillByDefault(Return(otherAddressesSpan));
  ON_CALL(*storeUop2, getData()).WillByDefault(Return(dataSpan));
  queue.addStore(storeUopPtr2);
  queue.supplyStoreData(storeUopPtr2);

  EXPECT_FALSE(queue.commitStore(storeUopPtr2));
  EXPECT_EQ(queue.getViolatingLoad(), nullptr);
}

// Tests that a load reading an address written by two older stores is forwarded
// the youngest store's data, and only that
TEST_P(LoadStoreQueueTest, ForwardFromYoungestMatchingStore) {
  auto queue = getQueue();

  storeUop->setSequenceId(0);
  storeUop->setInstructionId(0);
  storeUop2->setSequenceId(1);
  storeUop2->setInstructionId(1);
  loadUop->setSequenceId(2);
  loadUop->setInstructionId(2);

  // Both stores write byte 1, with different values
  std::vector<memory::MemoryAccessTarget> sameAddresses = {{1, 1}};
  span<const memory::MemoryAccessTarget> sameAddressesSpan = {
      sameAddresses.data(), sameAddresses.size()};
  std::vector<RegisterValue> olderData = {static_cast<uint8_t>(0x01)};
  span<const RegisterValue> olderDataSpan = {olderData.data(),
                                             olderData.size()};
  std::vector<RegisterValue> youngerData = {static_cast<uint8_t>(0x10)};
  span<const RegisterValue> youngerDataSpan = {youngerData.data(),
                                               youngerData.size()};
  ON_CALL(*storeUop, getGeneratedAddresses())
      .WillByDefault(Return(sameAddressesSpan));
  ON_CALL(*storeUop, getData()).WillByDefault(Return(olderDataSpan));
  ON_CALL(*storeUop2, isStoreAddress()).WillByDefault(Return(true));
  ON_CALL(*storeUop2, isStoreData()).WillByDefault(Return(true));
  ON_CALL(*storeUop2, getGeneratedAddresses())
      .WillByDefault(Return(sameAddressesSpan));
  ON_CALL(*storeUop2, getData()).WillByDefault(Return(youngerDataSpan));
  ON_CALL(*loadUop, getGeneratedAddresses())
      .WillByDefault(Return(sameAddressesSpan));

  loadUop->delegateExecute();
  loadUop->delegateSupplyData();

  queue.addStore(storeUopPtr);
  queue.addStore(storeUopPtr2);
  queue.addLoad(loadUopPtr);
  queue.supplyStoreData(storeUopPtr);
  queue.supplyStoreData(storeUopPtr2);
  queue.startLoad(loadUopPtr);

  // The older store's value is overwritten by the younger store, so isn't
  // forwarded
  EXPECT_CALL(*loadUop, supplyData(_, _)).Times(0);
  EXPECT_CALL(*loadUop, execute()).Times(0);
  EXPECT_FALSE(queue.commitStore(storeUopPtr));

  // The younger store forwards its value and the load completes
  EXPECT_CALL(*loadUop,
              supplyData(1, Property(&RegisterValue::get<uint8_t>, 0x10)))
      .Times(1);
  EXPECT_CALL(*loadUop, execute()).Times(1);
  EXPECT_FALSE(queue.commitStore(storeUopPtr2));
  queue.tick();
  EXPECT_EQ(completionSlots[0].getTailSlots()[0].get(), loadUop);
}

// Tests that a fully forwarded load which raises an exception when executed is
// passed to the exception handler rather than to writeback
TEST_P(LoadStoreQueueTest, ForwardedLoadException) {
  auto queue = getQueue();

  storeUop->setSequenceId(0);
  storeUop->setInstructionId(0);
  loadUop->setSequenceId(1);
  loadUop->setInstructionId(1);

  // The load reads exactly what the store writes (the fixture's {0, 1})
  loadUop->delegateSupplyData();
  loadUop->setExceptionEncountered(true);

  queue.addStore(storeUopPtr);
  queue.addLoad(loadUopPtr);
  queue.supplyStoreData(storeUopPtr);
  queue.startLoad(loadUopPtr);

  // The store's commit forwards the data and executes the load
  EXPECT_CALL(*loadUop, execute()).Times(1);
  queue.commitStore(storeUopPtr);

  ASSERT_EQ(raisedExceptions.size(), 1);
  EXPECT_EQ(raisedExceptions[0].get(), loadUop);

  EXPECT_CALL(forwardOperandsHandler, forwardOperands(_, _)).Times(0);
  queue.tick();
  EXPECT_EQ(completionSlots[0].getTailSlots()[0], nullptr);
}

// Tests that a load with no addresses which raises an exception when executed
// is passed to the exception handler rather than to writeback
TEST_P(LoadStoreQueueTest, NoAddressLoadException) {
  auto queue = getQueue();
  loadUop->setSequenceId(1);

  span<const memory::MemoryAccessTarget> emptyAddressesSpan = {};
  ON_CALL(*loadUop, getGeneratedAddresses())
      .WillByDefault(Return(emptyAddressesSpan));
  loadUop->setExceptionEncountered(true);

  // Executed straight away in startLoad
  EXPECT_CALL(*loadUop, execute()).Times(1);
  queue.addLoad(loadUopPtr);
  queue.startLoad(loadUopPtr);

  ASSERT_EQ(raisedExceptions.size(), 1);
  EXPECT_EQ(raisedExceptions[0].get(), loadUop);

  EXPECT_CALL(forwardOperandsHandler, forwardOperands(_, _)).Times(0);
  queue.tick();
  EXPECT_EQ(completionSlots[0].getTailSlots()[0], nullptr);
}

// Tests that a load just below a store's addresses doesn't overlap it
TEST_P(LoadStoreQueueTest, NoViolationLoadBelowStore) {
  auto queue = getQueue();

  // The store writes byte 1; the load reads byte 0
  std::vector<memory::MemoryAccessTarget> storeAddresses = {{1, 1}};
  span<const memory::MemoryAccessTarget> storeAddressesSpan = {
      storeAddresses.data(), storeAddresses.size()};
  ON_CALL(*storeUop, getGeneratedAddresses())
      .WillByDefault(Return(storeAddressesSpan));
  std::vector<memory::MemoryAccessTarget> loadAddresses = {{0, 1}};
  span<const memory::MemoryAccessTarget> loadAddressesSpan = {
      loadAddresses.data(), loadAddresses.size()};
  ON_CALL(*loadUop, getGeneratedAddresses())
      .WillByDefault(Return(loadAddressesSpan));

  EXPECT_FALSE(executeRAWSequence(queue));
  EXPECT_EQ(queue.getViolatingLoad(), nullptr);
}

// Tests that when several loads violate, the oldest is reported, so the flush
// covers all of them
TEST_P(LoadStoreQueueTest, OldestViolatingLoadReported) {
  auto queue = getQueue();

  storeUop->setSequenceId(0);
  storeUop->setInstructionId(0);
  loadUop->setSequenceId(1);
  loadUop->setInstructionId(1);
  loadUop2->setSequenceId(2);
  loadUop2->setInstructionId(2);

  // Both loads read bytes 0-1, overlapping the store's byte 0. They're larger
  // than the store, so neither is forwarded to
  std::vector<memory::MemoryAccessTarget> loadAddresses = {{0, 2}};
  span<const memory::MemoryAccessTarget> loadAddressesSpan = {
      loadAddresses.data(), loadAddresses.size()};
  ON_CALL(*loadUop, getGeneratedAddresses())
      .WillByDefault(Return(loadAddressesSpan));
  ON_CALL(*loadUop2, getGeneratedAddresses())
      .WillByDefault(Return(loadAddressesSpan));

  queue.addStore(storeUopPtr);
  queue.addLoad(loadUopPtr);
  queue.addLoad(loadUopPtr2);
  queue.supplyStoreData(storeUopPtr);

  // Both read memory before the store committed
  queue.startLoad(loadUopPtr2);
  queue.startLoad(loadUopPtr);
  loadUop->setExecuted(true);
  loadUop2->setExecuted(true);

  EXPECT_TRUE(queue.commitStore(storeUopPtr));
  EXPECT_EQ(queue.getViolatingLoad(), loadUopPtr);
}

// Tests that store data is matched to its store by micro-op index as well as
// instruction ID, for macro-ops split into several store micro-ops
TEST_P(LoadStoreQueueTest, StoreDataMatchedByMicroOpIndex) {
  auto queue = getQueue();

  // Two store micro-ops of one macro-op, writing different values
  storeUop->setSequenceId(0);
  storeUop->setInstructionId(0);
  storeUop->setMicroOpIndex(0);
  storeUop2->setSequenceId(1);
  storeUop2->setInstructionId(0);
  storeUop2->setMicroOpIndex(1);

  std::vector<memory::MemoryAccessTarget> addresses2 = {{8, 1}};
  span<const memory::MemoryAccessTarget> addressesSpan2 = {addresses2.data(),
                                                           addresses2.size()};
  std::vector<RegisterValue> data2 = {static_cast<uint8_t>(0x10)};
  span<const RegisterValue> dataSpan2 = {data2.data(), data2.size()};
  ON_CALL(*storeUop2, isStoreAddress()).WillByDefault(Return(true));
  ON_CALL(*storeUop2, isStoreData()).WillByDefault(Return(true));
  ON_CALL(*storeUop2, getGeneratedAddresses())
      .WillByDefault(Return(addressesSpan2));
  ON_CALL(*storeUop2, getData()).WillByDefault(Return(dataSpan2));

  queue.addStore(storeUopPtr);
  queue.addStore(storeUopPtr2);
  // The second micro-op's data arrives first
  queue.supplyStoreData(storeUopPtr2);
  queue.supplyStoreData(storeUopPtr);
  queue.commitStore(storeUopPtr);
  queue.commitStore(storeUopPtr2);

  // Each micro-op writes its own value
  EXPECT_CALL(*mmu,
              requestWrite(storeUopPtr, Truly([](span<const RegisterValue> d) {
                             return d.size() == 1 && d[0].get<uint8_t>() == 1;
                           })))
      .WillOnce(Return(memory::requestSuccess::SUCCESS));
  EXPECT_CALL(*mmu, requestWrite(storeUopPtr2,
                                 Truly([](span<const RegisterValue> d) {
                                   return d.size() == 1 &&
                                          d[0].get<uint8_t>() == 0x10;
                                 })))
      .WillOnce(Return(memory::requestSuccess::SUCCESS));
  queue.tick();
}

// Tests that a load flushed while waiting for a store's forward gets nothing
// when the store commits
TEST_P(LoadStoreQueueTest, FlushedLoadNotForwardedTo) {
  auto queue = getQueue();

  storeUop->setSequenceId(0);
  storeUop->setInstructionId(0);
  loadUop->setSequenceId(1);
  loadUop->setInstructionId(1);

  // The load reads exactly what the store writes (the fixture's {0, 1}), so
  // waits for its forward
  queue.addStore(storeUopPtr);
  queue.addLoad(loadUopPtr);
  queue.supplyStoreData(storeUopPtr);
  queue.startLoad(loadUopPtr);

  loadUop->setFlushed();
  queue.purgeFlushed();

  EXPECT_CALL(*loadUop, supplyData(_, _)).Times(0);
  EXPECT_CALL(*loadUop, execute()).Times(0);
  EXPECT_FALSE(queue.commitStore(storeUopPtr));

  EXPECT_CALL(*mmu, requestRead(_)).Times(0);
  queue.tick();
  queue.tick();
  EXPECT_EQ(completionSlots[0].getTailSlots()[0], nullptr);
}

// Tests that a committed load is no longer checked for violations against
// later stores
TEST_P(LoadStoreQueueTest, CommittedLoadNotViolating) {
  auto queue = getQueue();

  loadUop->setSequenceId(0);
  loadUop->setInstructionId(0);
  storeUop->setSequenceId(1);
  storeUop->setInstructionId(1);

  // The load reads memory and commits
  queue.addLoad(loadUopPtr);
  queue.startLoad(loadUopPtr);
  loadUop->setExecuted(true);
  queue.commitLoad(loadUopPtr);

  // A younger store to the same address then commits: the load correctly read
  // the value from before it, so this isn't a violation
  queue.addStore(storeUopPtr);
  queue.supplyStoreData(storeUopPtr);
  EXPECT_FALSE(queue.commitStore(storeUopPtr));
  EXPECT_EQ(queue.getViolatingLoad(), nullptr);
}

INSTANTIATE_TEST_SUITE_P(LoadStoreQueueTests, LoadStoreQueueTest,
                         ::testing::Values<bool>(false, true));

}  // namespace pipeline
}  // namespace simeng
