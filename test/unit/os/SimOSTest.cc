#include <memory>

#include "../ConfigInit.hh"
#include "gtest/gtest.h"
#include "simeng/OS/Process.hh"
#include "simeng/OS/SimOS.hh"
#include "simeng/memory/SimpleMem.hh"

namespace {

class SimOSTest : public ::testing::Test {
 protected:
  void SetUp() override {
    // Set a config file with only the options required by the aarch64
    // architecture class to function
    simeng::ConfigInit configInit(
        simeng::config::ISA::AArch64,
        "{Core: {Simulation-Mode: emulation, Vector-Length: 128, "
        "Streaming-Vector-Length: 128}, "
        "Process-Image: {Stack-Size: 10000}, "
        "Memory-Hierarchy: {DRAM: {Size: 4194304}}, "
        "CPU-Info: {Generate-Special-Dir: False}}");

    // Create the simulation memory
    const size_t memorySize = simeng::config::SimInfo::getValue<size_t>(
        simeng::config::SimInfo::getConfig()["Memory-Hierarchy"]["DRAM"]
                                            ["Size"]);

    memory_ = std::make_shared<simeng::memory::SimpleMem>(memorySize);

    // Create the instance of the OS
    defaultPrg_ = simeng::span<char>(reinterpret_cast<char*>(simeng::OS::hex_),
                                     sizeof(simeng::OS::hex_));
    OS_ = std::make_shared<simeng::OS::SimOS>(
        memory_, defaultPrg_, [](const simeng::OS::SyscallResult) {}, []() {});
  }

  std::shared_ptr<simeng::OS::SimOS> OS_;
  std::shared_ptr<simeng::memory::Mem> memory_;
  simeng::span<char> defaultPrg_;
};

// Test that we can create an SimOS object
TEST_F(SimOSTest, CreateSimOS) {
  // Check default process created. Initial process TID = 1
  const std::shared_ptr<simeng::OS::Process> proc = OS_->getProcess(1);
  EXPECT_GT(proc->getHeapStart(), 0);
  EXPECT_GT(proc->getMmapStart(), proc->getHeapStart());
  EXPECT_GT(proc->getStackPointer(), proc->getMmapStart());
  EXPECT_TRUE(proc->isValid());
  // Check CPU context
  // PC is always 0 for processes assembled by SimEng
  EXPECT_EQ(proc->context_.pc, 0);
  EXPECT_GT(proc->context_.progByteLen, 0);
  EXPECT_GT(proc->context_.sp, 0);
  EXPECT_GT(proc->context_.regFile.size(), 0);
  // Check Initial Process' state
  EXPECT_EQ(proc->status_, simeng::OS::procStatus::waiting);

  // Check syscallHandler created
  EXPECT_TRUE(OS_->getSyscallHandler());
}

TEST_F(SimOSTest, CreateProcess) {
  // Starts with initial process after construction
  EXPECT_EQ(OS_->getNumProcesses(), 1);

  // Create new processes
  uint64_t procTid = OS_->createProcess(defaultPrg_);
  EXPECT_EQ(procTid, 2);
  EXPECT_EQ(OS_->getNumProcesses(), 2);

  procTid = OS_->createProcess(defaultPrg_);
  EXPECT_EQ(procTid, 3);
  EXPECT_EQ(OS_->getNumProcesses(), 3);
}

TEST_F(SimOSTest, TerminateKnownTID) {
  // Starts with initial process after construction
  EXPECT_EQ(OS_->getNumProcesses(), 1);

  uint64_t procTid = OS_->createProcess(defaultPrg_);
  EXPECT_EQ(OS_->getNumProcesses(), 2);

  OS_->terminateThread(procTid);
  EXPECT_EQ(OS_->getNumProcesses(), 1);
}

TEST_F(SimOSTest, TerminateUnknownTid) {
  // Starts with initial process after construction
  EXPECT_EQ(OS_->getNumProcesses(), 1);

  OS_->terminateThread(99);
  EXPECT_EQ(OS_->getNumProcesses(), 1);
}

TEST_F(SimOSTest, TerminateThreadGroupOnlyMatching) {
  // Starts with initial process after construction
  EXPECT_EQ(OS_->getNumProcesses(), 1);

  EXPECT_EQ(OS_->createProcess(defaultPrg_), 2);
  EXPECT_EQ(OS_->getNumProcesses(), 2);

  ASSERT_EQ(OS_->getProcess(1)->getTGID(), 1);
  ASSERT_EQ(OS_->getProcess(2)->getTGID(), 2);

  OS_->terminateThreadGroup(2);
  EXPECT_EQ(OS_->getNumProcesses(), 1);

  EXPECT_EQ(OS_->getProcess(1)->getTGID(), 1);
}

TEST_F(SimOSTest, ClearChildTid) {
  std::shared_ptr<simeng::OS::Process> proc = OS_->getProcess(1);

  uint64_t heapStart = proc->getHeapStart();
  proc->clearChildTid_ = heapStart;

  // Write data into the heap
  uint64_t paddr = proc->translate(heapStart);
  std::vector<char> data(64, 'X');
  memory_->sendUntimedData(data, paddr, 64);

  OS_->terminateThread(1);
  ASSERT_EQ(OS_->getNumProcesses(), 0);
  EXPECT_EQ(memory_->getUntimedData(paddr, 4), std::vector<char>(4, '\0'));
  EXPECT_EQ(memory_->getUntimedData(paddr + 4, 4), std::vector<char>(4, 'X'));
}

TEST_F(SimOSTest, ClearChildTidZero) {
  std::shared_ptr<simeng::OS::Process> proc = OS_->getProcess(1);

  proc->clearChildTid_ = 0;

  uint64_t paddr = proc->translate(0);
  std::vector<char> before =
      memory_->getUntimedData(paddr, sizeof(simeng::OS::hex_));

  OS_->terminateThread(1);
  ASSERT_EQ(OS_->getNumProcesses(), 0);
  EXPECT_EQ(memory_->getUntimedData(paddr, sizeof(simeng::OS::hex_)), before);
}

}  // namespace
