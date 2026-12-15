#include <sys/stat.h>
#include <unistd.h>

#include <memory>

#include "gtest/gtest.h"
#include "simeng/OS/Constants.hh"
#include "simeng/OS/Errno.hh"
#include "simeng/OS/MemRegion.hh"
#include "simeng/OS/Process.hh"
#include "simeng/OS/SimOS.hh"
#include "simeng/OS/Vma.hh"
#include "simeng/version.hh"

using namespace simeng::OS;
using namespace syscalls::mmap::flags;
using namespace linux_errno;

namespace {
class VirtMemTest : public ::testing::Test {
 protected:
  const uint64_t heapSize_ = 100000;
  const uint64_t stackSize_ = 8388608;

  const std::string partialConfig =
      "{Core: {ISA: AArch64, Simulation-Mode: emulation, Clock-Frequency-GHz: "
      "2.5}, "
      "Process-Image: {Heap-Size: " +
      std::to_string(heapSize_) +
      ", Stack-Size: " +
      std::to_string(stackSize_) +
      "}, "
      "Memory-Hierarchy: {DRAM: {Interface-Type: Flat, Size: 4194304}}, "
      "CPU-Info: {Generate-Special-Dir: False}}";

  void SetUp() override {
    simeng::config::SimInfo::generateDefault(simeng::config::ISA::AArch64, true);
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

  std::vector<std::pair<uint64_t, uint64_t>> vmaRanges() {
    std::vector<std::pair<uint64_t, uint64_t>> ranges;
    auto& vmas = process_->getMemRegion()->getVmaList();
    for (auto& vma : vmas) ranges.push_back({vma.vmStart_, vma.vmEnd_});
    return ranges;
  }

  std::shared_ptr<simeng::memory::Mem> memory_;
  std::unique_ptr<SimOS> os_;
  std::shared_ptr<Process> process_;
  size_t baseVmaSize_;
};

TEST_F(VirtMemTest, MmapSysCallNoAddressNoFile) {
  // Inject fake syscall into queue
  os_->getSyscallHandler()->receiveSyscall({});

  int64_t retVal = os_->getSyscallHandler()->mmap(
      0, 4096, 0, SIMENG_MAP_PRIVATE | SIMENG_MAP_ANONYMOUS, -1, 0);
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

  int64_t retVal = os_->getSyscallHandler()->mmap(
      0, 4096, 0, SIMENG_MAP_PRIVATE | SIMENG_MAP_ANONYMOUS, -1, 0);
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

  int64_t retVal = os_->getSyscallHandler()->mmap(
      mmapStart - 4 * PAGE_SIZE, 4096, 0,
      SIMENG_MAP_PRIVATE | SIMENG_MAP_ANONYMOUS, -1, 0);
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

  int64_t retAddr = os_->getSyscallHandler()->mmap(
      mmapStart, 4096, 0, SIMENG_MAP_PRIVATE | SIMENG_MAP_ANONYMOUS, -1, 0);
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

  int64_t retVal = os_->getSyscallHandler()->mmap(mmapStart, 21, 0,
                                                  SIMENG_MAP_PRIVATE, fd, 0);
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

  int64_t retVal = os_->getSyscallHandler()->mmap(
      mmapStart, 4096, 0, SIMENG_MAP_PRIVATE, fd, PAGE_SIZE);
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

  int64_t retVal = os_->getSyscallHandler()->mmap(mmapStart, PAGE_SIZE * 2, 0,
                                                  SIMENG_MAP_PRIVATE, fd, 0);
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

TEST_F(VirtMemTest, InitialLayout) {
  auto memRegion = process_->getMemRegion();
  const uint64_t brk = upAlign(sizeof(hex_), PAGE_SIZE);
  const uint64_t heapEnd = brk + upAlign(heapSize_, PAGE_SIZE);
  const uint64_t stackTop = 1ull << 48;

  ASSERT_EQ(memRegion->getVMASize(), 3);
  std::vector<std::pair<uint64_t, uint64_t>> ranges = vmaRanges();

  EXPECT_EQ(ranges, (std::vector<std::pair<uint64_t, uint64_t>>{
                        {0, brk},
                        {brk, heapEnd},
                        {stackTop - stackSize_, stackTop},
                    }));

  EXPECT_EQ(process_->getHeapStart(), brk);
  EXPECT_EQ(memRegion->getBrk(), brk);
  EXPECT_GT(process_->getStackPointer(), stackTop - stackSize_);
  EXPECT_LT(process_->getStackPointer(), stackTop);
  for (auto& vma : process_->getMemRegion()->getVmaList())
    EXPECT_FALSE(vma.hasFile());
}

TEST_F(VirtMemTest, MmapFixedAtZero) {
  os_->getSyscallHandler()->receiveSyscall({});
  auto before = vmaRanges();

  // MAP_FIXED below mmap_min_addr is refused
  EXPECT_EQ(
      os_->getSyscallHandler()->mmap(
          0, PAGE_SIZE, 0,
          SIMENG_MAP_PRIVATE | SIMENG_MAP_ANONYMOUS | SIMENG_MAP_FIXED, -1, 0),
      -LINUX_EPERM);
  EXPECT_EQ(
      os_->getSyscallHandler()->mmap(
          0x10, PAGE_SIZE, 0,
          SIMENG_MAP_PRIVATE | SIMENG_MAP_ANONYMOUS | SIMENG_MAP_FIXED, -1, 0),
      -LINUX_EPERM);
  EXPECT_EQ(vmaRanges(), before);

  // Without MAP_FIXED, 0 means "no hint" and mapping goes elsewhere
  EXPECT_GT(
      os_->getSyscallHandler()->mmap(
          0, PAGE_SIZE, 0, SIMENG_MAP_PRIVATE | SIMENG_MAP_ANONYMOUS, -1, 0),
      0);
  EXPECT_EQ(process_->getMemRegion()->getVMASize(), before.size() + 1);
}

TEST_F(VirtMemTest, MmapFullUnchanged) {
  os_->getSyscallHandler()->receiveSyscall({});
  auto* handler = os_->getSyscallHandler().get();
  const auto before = vmaRanges();

  // Larger than the whole mmap area
  EXPECT_EQ(handler->mmap(0, 1ull << 48, 3,
                          SIMENG_MAP_PRIVATE | SIMENG_MAP_ANONYMOUS, -1, 0),
            -LINUX_ENOMEM);
  EXPECT_EQ(vmaRanges(), before);

  // Length wraps to 0 when page-aligned
  EXPECT_EQ(handler->mmap(0, UINT64_MAX, 3,
                          SIMENG_MAP_PRIVATE | SIMENG_MAP_ANONYMOUS, -1, 0),
            -LINUX_ENOMEM);
  EXPECT_EQ(vmaRanges(), before);

  // Zero length
  EXPECT_EQ(
      handler->mmap(0, 0, 3, SIMENG_MAP_PRIVATE | SIMENG_MAP_ANONYMOUS, -1, 0),
      -LINUX_EINVAL);
  EXPECT_EQ(vmaRanges(), before);

  // MAP_FIXED range running past 2^64
  EXPECT_EQ(
      handler->mmap(
          0xFFFFFFFFFFFF0000, 2 * PAGE_SIZE, 3,
          SIMENG_MAP_PRIVATE | SIMENG_MAP_ANONYMOUS | SIMENG_MAP_FIXED, -1, 0),
      -LINUX_ENOMEM);
  EXPECT_EQ(vmaRanges(), before);

  // The region still works afterwards
  int64_t ret = handler->mmap(0, PAGE_SIZE, 3,
                              SIMENG_MAP_PRIVATE | SIMENG_MAP_ANONYMOUS, -1, 0);
  EXPECT_GT(ret, 0);
  EXPECT_EQ(vmaRanges().size(), before.size() + 1);
}

TEST_F(VirtMemTest, MunmapInvalidLength) {
  os_->getSyscallHandler()->receiveSyscall({});
  auto* handler = os_->getSyscallHandler().get();

  // A two-page mapping for the bad calls to split or overlap
  int64_t addr = handler->mmap(
      0, 2 * PAGE_SIZE, 3, SIMENG_MAP_PRIVATE | SIMENG_MAP_ANONYMOUS, -1, 0);
  ASSERT_GT(addr, 0);
  const auto before = vmaRanges();

  EXPECT_EQ(handler->munmap(addr, 0), -LINUX_EINVAL);
  EXPECT_EQ(vmaRanges(), before);

  EXPECT_EQ(handler->munmap(addr, UINT64_MAX - PAGE_SIZE), -LINUX_EINVAL);
  EXPECT_EQ(vmaRanges(), before);

  EXPECT_EQ(handler->munmap(addr, 1ull << 48), -LINUX_EINVAL);
  EXPECT_EQ(vmaRanges(), before);

  EXPECT_EQ(handler->munmap(addr + 1, PAGE_SIZE), -LINUX_EINVAL);
  EXPECT_EQ(vmaRanges(), before);

  // A valid unmap still works
  EXPECT_EQ(handler->munmap(addr, 2 * PAGE_SIZE), 2 * PAGE_SIZE);
  EXPECT_EQ(vmaRanges().size(), before.size() - 1);
  EXPECT_EQ(process_->getMemRegion()->getVMAFromAddr(addr).vmSize_, 0);
}

TEST_F(VirtMemTest, BrkShrinkRegrowZeroed) {
  os_->getSyscallHandler()->receiveSyscall({});
  auto* handler = os_->getSyscallHandler().get();
  const uint64_t noMapping =
      masks::faults::pagetable::FAULT | masks::faults::pagetable::TRANSLATE;

  // First page above the up-front (reserved) heap
  const uint64_t brkStart = process_->getHeapStart();
  const uint64_t reservedEnd = brkStart + upAlign(heapSize_, PAGE_SIZE);
  const uint64_t page = reservedEnd;

  // Grow past the reserved heap; the new page is backed on demand
  EXPECT_EQ(handler->brk(page + PAGE_SIZE), page + PAGE_SIZE);
  EXPECT_EQ(process_->translate(page), noMapping);
  os_->handleVAddrTranslation(page, process_->getTID());
  uint64_t paddr = process_->translate(page);
  ASSERT_NE(paddr, noMapping);

  // Write data into it
  std::vector<char> data(64, 'X');
  memory_->sendUntimedData(data, paddr, data.size());
  ASSERT_EQ(memory_->getUntimedData(paddr, data.size()), data);

  // Shrink back to the end of the reserved heap: the page is released
  EXPECT_EQ(handler->brk(reservedEnd), reservedEnd);
  EXPECT_EQ(process_->getMemRegion()->getVMAFromAddr(page).vmSize_, 0);
  EXPECT_EQ(process_->translate(page), noMapping);

  // Grow again: a fresh page, which reads as zeros
  EXPECT_EQ(handler->brk(page + PAGE_SIZE), page + PAGE_SIZE);
  EXPECT_EQ(process_->translate(page), noMapping);
  os_->handleVAddrTranslation(page, process_->getTID());
  uint64_t newPaddr = process_->translate(page);
  ASSERT_NE(newPaddr, noMapping);
  EXPECT_EQ(memory_->getUntimedData(newPaddr, data.size()),
            std::vector<char>(data.size(), '\0'));
}

TEST_F(VirtMemTest, MmapFixedOverStack) {
  os_->getSyscallHandler()->receiveSyscall({});
  auto* handler = os_->getSyscallHandler().get();
  const uint64_t noMapping =
      masks::faults::pagetable::FAULT | masks::faults::pagetable::TRANSLATE;
  const uint64_t stackTop = 1ull << 48;
  const uint64_t stackBottom = stackTop - stackSize_;

  // The initial stack page is backed up front; remember where and what it holds
  const uint64_t sp = process_->getStackPointer();
  const uint64_t spPaddr = process_->translate(sp);
  ASSERT_NE(spPaddr, noMapping);
  const std::vector<char> spData = memory_->getUntimedData(spPaddr, 64);

  // Map two pages over the lower part of the stack
  const uint64_t fixedAddr = stackBottom + 4 * PAGE_SIZE;
  EXPECT_EQ(
      handler->mmap(
          fixedAddr, 2 * PAGE_SIZE, 3,
          SIMENG_MAP_PRIVATE | SIMENG_MAP_ANONYMOUS | SIMENG_MAP_FIXED, -1, 0),
      fixedAddr);

  // The stack VMA is split around the new mapping
  auto ranges = vmaRanges();
  auto contains = [&](uint64_t s, uint64_t e) {
    return std::find(ranges.begin(), ranges.end(), std::make_pair(s, e)) !=
           ranges.end();
  };
  EXPECT_TRUE(contains(stackBottom, fixedAddr));
  EXPECT_TRUE(contains(fixedAddr, fixedAddr + 2 * PAGE_SIZE));
  EXPECT_TRUE(contains(fixedAddr + 2 * PAGE_SIZE, stackTop));

  // Both remaining parts of the stack, and the new mapping, fault in on demand
  for (uint64_t addr : {stackBottom, fixedAddr, fixedAddr + 2 * PAGE_SIZE}) {
    EXPECT_EQ(process_->translate(addr), noMapping) << std::hex << addr;
    os_->handleVAddrTranslation(addr, process_->getTID());
    uint64_t paddr = process_->translate(addr);
    EXPECT_NE(paddr, noMapping) << std::hex << addr;
    EXPECT_EQ(memory_->getUntimedData(paddr, 64), std::vector<char>(64, '\0'));
  }

  // Below the stack (guard gap) there is no VMA, so nothing is mapped
  os_->handleVAddrTranslation(stackBottom - PAGE_SIZE, process_->getTID());
  EXPECT_EQ(process_->translate(stackBottom - PAGE_SIZE), noMapping);

  // The initial stack is untouched
  EXPECT_EQ(process_->translate(sp), spPaddr);
  EXPECT_EQ(memory_->getUntimedData(spPaddr, 64), spData);
}

TEST_F(VirtMemTest, MmapArgumentErrors) {
  os_->getSyscallHandler()->receiveSyscall({});
  auto* handler = os_->getSyscallHandler().get();
  const auto before = vmaRanges();
  const int anon = SIMENG_MAP_PRIVATE | SIMENG_MAP_ANONYMOUS;

  // Neither MAP_SHARED nor MAP_PRIVATE
  EXPECT_EQ(handler->mmap(0, PAGE_SIZE, 3, SIMENG_MAP_ANONYMOUS, -1, 0),
            -LINUX_EINVAL);
  // Offset not page-aligned
  EXPECT_EQ(handler->mmap(0, PAGE_SIZE, 3, anon, -1, 4096), -LINUX_EINVAL);
  // Not anonymous, so the fd must be valid
  EXPECT_EQ(handler->mmap(0, PAGE_SIZE, 3, SIMENG_MAP_PRIVATE, -1, 0),
            -LINUX_EBADF);
  EXPECT_EQ(vmaRanges(), before);

  // MAP_ANONYMOUS ignores the fd, even one that isn't open
  EXPECT_GT(handler->mmap(0, PAGE_SIZE, 3, anon, 5, 0), 0);
  EXPECT_EQ(vmaRanges().size(), before.size() + 1);
}

// Guest fd 0 is the host's stdin, which can't be mapped unless it is a
// regular file (a tty, pipe or /dev/null gives -ENODEV, as on Linux)
TEST_F(VirtMemTest, MmapNonRegularFile) {
  struct ::stat st;
  if (fstat(STDIN_FILENO, &st) == 0 && S_ISREG(st.st_mode))
    GTEST_SKIP() << "Host stdin is a regular file";

  os_->getSyscallHandler()->receiveSyscall({});
  auto* handler = os_->getSyscallHandler().get();
  const auto before = vmaRanges();

  EXPECT_EQ(handler->mmap(0, PAGE_SIZE, 3, SIMENG_MAP_PRIVATE, 0, 0),
            -LINUX_ENODEV);
  EXPECT_EQ(vmaRanges(), before);
}

}  // namespace
