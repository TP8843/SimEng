#include <memory>
#include "gtest/gtest.h"
#include "simeng/OS/Constants.hh"
#include "simeng/OS/MemRegion.hh"
#include "simeng/OS/Process.hh"
#include "simeng/OS/SimOS.hh"
#include "simeng/OS/Vma.hh"
#include "simeng/version.hh"

using namespace simeng::OS;

namespace {
class VirtMemTest : public ::testing::Test {
 protected:
  const std::string partialConfig =
    "{Core: {ISA: AArch64, Simulation-Mode: emulation, Clock-Frequency-GHz: 2.5}, "
    "Process-Image: {Heap-Size: 100000, Stack-Size: 100000}, "
    "Memory-Hierarchy: {DRAM: {Interface-Type: Flat, Size: 4194304}}, "
    "CPU-Info: {Generate-Special-Dir: False}}";
   
  void SetUp() override {
    simeng::config::SimInfo::addToConfig(partialConfig);

    memory_ = std::make_shared<simeng::memory::SimpleMem>(
      simeng::config::SimInfo::getValue<size_t>(
        simeng::config::SimInfo::getConfig()["Memory-Hierarchy"]["DRAM"]["Size"]));
    os_ = std::make_unique<SimOS>(
      memory_, simeng::span<char>(reinterpret_cast<char*>(hex_), sizeof(hex_)),
      [](const SyscallResult) {}, []() {});
    process_ = os_->getProcess(1);
    baseVmaSize_ = process_->getMemRegion()->getVMASize();
  }

  std::shared_ptr<simeng::memory::Mem> memory_;
  std::unique_ptr<SimOS> os_;
  std::shared_ptr<Process> process_;
  size_t baseVmaSize_;
};

TEST_F(VirtMemTest, MmapSysCallNoAddressNoFile) {
  // Inject fake syscall into queue
  os_->getSyscallHandler()->receiveSyscall({});

  int64_t retVal = os_->getSyscallHandler()->mmap(0, 4096, 0, 0, -1, 0);
  ASSERT_GT(retVal, 0);
  ASSERT_EQ(process_->getMemRegion()->getVMASize(), baseVmaSize_ + 1);

  VMA vma = process_->getMemRegion()->getVMAFromAddr(retVal);
  ASSERT_NE(vma.vmSize_, 0);

  uint64_t mmapStart =
      process_->getMmapStart();
  ASSERT_EQ(vma.vmStart_, mmapStart - PAGE_SIZE);
  ASSERT_EQ(vma.vmEnd_, mmapStart);
  ASSERT_EQ(vma.vmSize_, PAGE_SIZE);
  ASSERT_EQ(vma.hasFile(), false);
}

TEST_F(VirtMemTest, MmapSysCallNoAddressPageFault) {
  // Inject fake syscall into queue
  os_->getSyscallHandler()->receiveSyscall({});

  int64_t retVal = os_->getSyscallHandler()->mmap(0, 4096, 0, 0, -1, 0);
  ASSERT_NE(retVal, 0);
  ASSERT_EQ(process_->getMemRegion()->getVMASize(), baseVmaSize_ + 1);

  VMA vma = process_->getMemRegion()->getVMAFromAddr(retVal);
  EXPECT_TRUE(vma.vmSize_ != 0);

  uint64_t mmapStart =
  process_->getMmapStart();
  ASSERT_EQ(vma.vmStart_, mmapStart - PAGE_SIZE);
  ASSERT_EQ(vma.vmEnd_, mmapStart);
  ASSERT_EQ(vma.vmSize_, PAGE_SIZE);
  ASSERT_EQ(vma.hasFile(), false);

  uint64_t paddr = process_->translate(vma.vmStart_);
  ASSERT_EQ(paddr, masks::faults::pagetable::FAULT |
                       masks::faults::pagetable::TRANSLATE);
  os_->handleVAddrTranslation(vma.vmStart_, process_->getTID());
  paddr = process_->translate(vma.vmStart_);
  ASSERT_NE(paddr, masks::faults::pagetable::FAULT |
                       masks::faults::pagetable::TRANSLATE);

  uint64_t paddrWOffset = process_->translate(vma.vmStart_ + 20);
  ASSERT_EQ(paddrWOffset, paddr + 20);
}

TEST_F(VirtMemTest, MmapSysCallOnAddressAndPageFault) {
  uint64_t mmapStart =
      process_->getMmapStart();

  // Inject fake syscall into queue
  os_->getSyscallHandler()->receiveSyscall({});

  int64_t retVal =
      os_->getSyscallHandler()->mmap(mmapStart - 4 * PAGE_SIZE, 4096, 0, 0, -1, 0);
  ASSERT_GT(retVal, 0);
  ASSERT_EQ(process_->getMemRegion()->getVMASize(), baseVmaSize_ + 1);

  VMA vma = process_->getMemRegion()->getVMAFromAddr(retVal);
  ASSERT_NE(vma.vmSize_, 0);

  ASSERT_EQ(vma.vmStart_, mmapStart - 4 * PAGE_SIZE);
  ASSERT_EQ(vma.vmEnd_, mmapStart - 3 * PAGE_SIZE);
  ASSERT_EQ(vma.vmSize_, PAGE_SIZE);
  ASSERT_EQ(vma.hasFile(), false);

  uint64_t paddr = process_->translate(vma.vmStart_);
  ASSERT_EQ(paddr, masks::faults::pagetable::FAULT |
                       masks::faults::pagetable::TRANSLATE);
  os_->handleVAddrTranslation(vma.vmStart_, 1);
  paddr = process_->translate(vma.vmStart_);
  ASSERT_NE(paddr, masks::faults::pagetable::FAULT |
                       masks::faults::pagetable::TRANSLATE);

  uint64_t paddrWOffset =
      process_->translate(vma.vmStart_ + 20);
  ASSERT_EQ(paddrWOffset, paddr + 20);
}

TEST_F(VirtMemTest, UnmapSyscall) {
  uint64_t mmapStart =
      process_->getMmapStart();

  // Inject fake syscall into queue
  os_->getSyscallHandler()->receiveSyscall({});

  int64_t retAddr =
      os_->getSyscallHandler()->mmap(mmapStart, 4096, 0, 0, -1, 0);
  ASSERT_NE(retAddr, 0);
  ASSERT_EQ(os_->getProcess(1)->getMemRegion()->getVMASize(), baseVmaSize_ + 1);

  VMA vma = os_->getProcess(1)->getMemRegion()->getVMAFromAddr(retAddr);
  ASSERT_NE(vma.vmSize_, 0);

  ASSERT_EQ(vma.vmStart_, mmapStart - PAGE_SIZE);
  ASSERT_EQ(vma.vmEnd_, mmapStart);
  ASSERT_EQ(vma.vmSize_, PAGE_SIZE);
  ASSERT_EQ(vma.hasFile(), false);

  uint64_t paddr = process_->translate(vma.vmStart_);
  ASSERT_EQ(paddr, masks::faults::pagetable::FAULT |
                       masks::faults::pagetable::TRANSLATE);

  os_->handleVAddrTranslation(vma.vmStart_, 1);
  paddr = process_->translate(vma.vmStart_);
  ASSERT_NE(paddr, masks::faults::pagetable::FAULT |
                       masks::faults::pagetable::TRANSLATE);

  int64_t retVal = os_->getSyscallHandler()->munmap(vma.vmStart_, PAGE_SIZE);
  ASSERT_EQ(retVal, PAGE_SIZE);

  paddr = process_->translate(vma.vmStart_);
  ASSERT_EQ(paddr, masks::faults::pagetable::FAULT |
                       masks::faults::pagetable::TRANSLATE);

  ASSERT_EQ(process_->getMemRegion()->getVMASize(), baseVmaSize_);

  // Check that the VMA is removed after munmap
  vma = process_->getMemRegion()->getVMAFromAddr(retAddr);
  ASSERT_EQ(vma.vmSize_, 0);
}

TEST_F(VirtMemTest, MmapSyscallWithFileNoOffset) {
  std::string build_dir_path(SIMENG_BUILD_DIR);
  std::string fpath = build_dir_path + "/test/longtext.txt";

  uint64_t mmapStart = process_->getMmapStart();

  int fd = process_->fdArray_->allocateFDEntry(0, fpath.c_str(), O_RDWR,
                                                 0666);
  ASSERT_GE(fd, 3);

  // Inject fake syscall into queue
  os_->getSyscallHandler()->receiveSyscall({});

  int64_t retVal = os_->getSyscallHandler()->mmap(mmapStart, 21, 0, 0, fd,
                                                    0);
  ASSERT_NE(retVal, 0);
  ASSERT_EQ(process_->getMemRegion()->getVMASize(), baseVmaSize_ + 1);

  VMA vma = process_->getMemRegion()->getVMAFromAddr(retVal);
  ASSERT_GT(vma.vmSize_, 0);

  ASSERT_EQ(vma.vmStart_, mmapStart - PAGE_SIZE);
  ASSERT_EQ(vma.vmEnd_, mmapStart);
  ASSERT_EQ(vma.vmSize_, PAGE_SIZE);
  EXPECT_TRUE(vma.hasFile());
  ASSERT_EQ(vma.getFileSize(), 21);

  uint64_t paddr = process_->translate(vma.vmStart_);
  ASSERT_EQ(paddr, masks::faults::pagetable::FAULT |
                       masks::faults::pagetable::TRANSLATE);

  os_->handleVAddrTranslation(vma.vmStart_, 1);
  paddr = process_->translate(vma.vmStart_);
  ASSERT_NE(paddr, masks::faults::pagetable::FAULT |
                       masks::faults::pagetable::TRANSLATE);

  auto data = memory_->getUntimedData(paddr, vma.getFileSize());
  data.push_back('\0');

  std::string text = "111111111111111111111";
  ASSERT_EQ(text, std::string(data.data()));
}

TEST_F(VirtMemTest, MmapSyscallWithFileAndOffset) {
  std::string build_dir_path(SIMENG_BUILD_DIR);
  std::string fpath = build_dir_path + "/test/longtext.txt";

  uint64_t mmapStart =
      process_->getMmapStart();

  auto process = os_->getProcess(1);
  int fd = process->fdArray_->allocateFDEntry(0, fpath.c_str(), O_RDWR,
  0666); ASSERT_NE(fd, -1);

  // Inject fake syscall into queue
  os_->getSyscallHandler()->receiveSyscall({});

  int64_t retVal =
      os_->getSyscallHandler()->mmap(mmapStart, 4096, 0, 0, fd, PAGE_SIZE);
  ASSERT_NE(retVal, 0);
  ASSERT_EQ(process_->getMemRegion()->getVMASize(), baseVmaSize_ + 1);

  VMA vma = process_->getMemRegion()->getVMAFromAddr(retVal);
  ASSERT_NE(vma.vmSize_, 0);

  ASSERT_EQ(vma.vmStart_, mmapStart - PAGE_SIZE);
  ASSERT_EQ(vma.vmEnd_, mmapStart);
  ASSERT_EQ(vma.vmSize_, PAGE_SIZE);
  EXPECT_TRUE(vma.hasFile());
  ASSERT_EQ(vma.getFileSize(), 4096);

  uint64_t paddr = process_->translate(vma.vmStart_);
  ASSERT_EQ(paddr, masks::faults::pagetable::FAULT |
                       masks::faults::pagetable::TRANSLATE);

  os_->handleVAddrTranslation(vma.vmStart_, 1);
  paddr = process_->translate(vma.vmStart_);
  ASSERT_NE(paddr, masks::faults::pagetable::FAULT |
                       masks::faults::pagetable::TRANSLATE);

  auto data = memory_->getUntimedData(paddr, vma.getFileSize());
  data.push_back('\0');
  std::string text = "";
  for (int x = 0; x < 4096; x++) text += "2";
  ASSERT_EQ(text, std::string(data.data()));
}

TEST_F(VirtMemTest, MultiplePageFaultMmapSyscallWithFileAndOffset) {
  std::string build_dir_path(SIMENG_BUILD_DIR);
  std::string fpath = build_dir_path + "/test/longtext.txt";

  uint64_t mmapStart =
      process_->getMmapStart();
  int fd = process_->fdArray_->allocateFDEntry(0, fpath.c_str(), O_RDWR,
  0666); ASSERT_NE(fd, -1);

  // Inject fake syscall into queue
  os_->getSyscallHandler()->receiveSyscall({});

  int64_t retVal =
      os_->getSyscallHandler()->mmap(mmapStart, PAGE_SIZE * 2, 0, 0, fd, 0);
  ASSERT_NE(retVal, 0);
  ASSERT_EQ(process_->getMemRegion()->getVMASize(), baseVmaSize_ + 1);

  VMA vma = process_->getMemRegion()->getVMAFromAddr(retVal);
  ASSERT_NE(vma.vmSize_, 0);

  ASSERT_EQ(vma.vmStart_, mmapStart - 2 * PAGE_SIZE);
  ASSERT_EQ(vma.vmEnd_, mmapStart);
  ASSERT_EQ(vma.vmSize_, PAGE_SIZE * 2);
  EXPECT_TRUE(vma.hasFile());
  ASSERT_EQ(vma.getFileSize(), PAGE_SIZE * 2);

  uint64_t paddr = process_->translate(vma.vmStart_);
  ASSERT_EQ(paddr, masks::faults::pagetable::FAULT |
                       masks::faults::pagetable::TRANSLATE);

  os_->handleVAddrTranslation(vma.vmStart_, 1);
  paddr = process_->translate(vma.vmStart_);
  ASSERT_NE(paddr, masks::faults::pagetable::FAULT |
                       masks::faults::pagetable::TRANSLATE);

  auto data = memory_->getUntimedData(paddr, PAGE_SIZE);
  data.push_back('\0');
  std::string text = "";
  for (size_t x = 0; x < PAGE_SIZE; x++) text += "1";
  ASSERT_EQ(text, std::string(data.data()));

  paddr = process_->translate(vma.vmStart_ + PAGE_SIZE);
  ASSERT_EQ(paddr, masks::faults::pagetable::FAULT |
                       masks::faults::pagetable::TRANSLATE);

  os_->handleVAddrTranslation(vma.vmStart_ + PAGE_SIZE, 1);
  paddr = process_->translate(vma.vmStart_ + PAGE_SIZE);
  ASSERT_NE(paddr, masks::faults::pagetable::FAULT |
                       masks::faults::pagetable::TRANSLATE);

  data = memory_->getUntimedData(paddr, PAGE_SIZE + 1);
  data.push_back('\0');

  text = "";
  for (size_t x = 0; x < PAGE_SIZE; x++) text += "2";
  ASSERT_EQ(text, std::string(data.data()));
}

}  // namespace
