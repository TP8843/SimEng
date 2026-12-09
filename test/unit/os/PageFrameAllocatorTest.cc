#include <cstdint>
#include <iostream>

#include "gtest/gtest.h"
#include "simeng/OS/Constants.hh"
#include "simeng/OS/PageFrameAllocator.hh"
using namespace simeng::OS;
namespace {

TEST(PFATest, AllocateSinglePageFrame) {
  uint64_t memSize = 1024000000;
  simeng::OS::PageFrameAllocator allctr =
      simeng::OS::PageFrameAllocator(memSize);
  uint64_t addr = allctr.allocate(PAGE_SIZE);
  EXPECT_EQ(addr, 0);
  EXPECT_EQ(allctr.getNextFreeAddr(), PAGE_SIZE);
  EXPECT_EQ(allctr.getSizeLeft(), memSize - PAGE_SIZE);
};

TEST(PFATest, AllocateMultiplePageFramesIndividually) {
  uint64_t memSize = 1024000000;
  simeng::OS::PageFrameAllocator allctr =
      simeng::OS::PageFrameAllocator(memSize);
  uint64_t addr = allctr.allocate(PAGE_SIZE);
  EXPECT_EQ(addr, 0);
  EXPECT_EQ(allctr.getNextFreeAddr(), PAGE_SIZE);
  EXPECT_EQ(allctr.getSizeLeft(), memSize - PAGE_SIZE);

  addr = allctr.allocate(PAGE_SIZE);
  EXPECT_EQ(addr, PAGE_SIZE);
  EXPECT_EQ(allctr.getNextFreeAddr(), 2 * PAGE_SIZE);
  EXPECT_EQ(allctr.getSizeLeft(), memSize - 2 * PAGE_SIZE);
};

TEST(PFATest, AllocateMultiplePageFramesCollectively) {
  uint64_t memSize = 1024000000;
  simeng::OS::PageFrameAllocator allctr =
      simeng::OS::PageFrameAllocator(memSize);
  uint64_t addr = allctr.allocate(PAGE_SIZE * 4);
  EXPECT_EQ(addr, 0);
  EXPECT_EQ(allctr.getNextFreeAddr(), PAGE_SIZE * 4);
  EXPECT_EQ(allctr.getSizeLeft(), memSize - (PAGE_SIZE * 4));

  addr = allctr.allocate(PAGE_SIZE * 4);
  EXPECT_EQ(addr, PAGE_SIZE * 4);
  EXPECT_EQ(allctr.getNextFreeAddr(), (PAGE_SIZE * 4) * 2);
  EXPECT_EQ(allctr.getSizeLeft(), memSize - (PAGE_SIZE * 4 * 2));
};

TEST(PFATest, AllocateSizeSmallerThanPageSize) {
  uint64_t memSize = 1024000000;
  simeng::OS::PageFrameAllocator allctr =
      simeng::OS::PageFrameAllocator(memSize);
  uint64_t addr = allctr.allocate(381);
  EXPECT_EQ(addr, 0);
  EXPECT_EQ(allctr.getNextFreeAddr(), PAGE_SIZE);
  EXPECT_EQ(allctr.getSizeLeft(), memSize - PAGE_SIZE);
};

TEST(PFATest, AllocateUnalignedSizeGreaterThanPageSize) {
  uint64_t memSize = 1024000000;
  simeng::OS::PageFrameAllocator allctr =
      simeng::OS::PageFrameAllocator(memSize);
  uint64_t addr = allctr.allocate(PAGE_SIZE * 2 + 35);
  EXPECT_EQ(addr, 0);
  EXPECT_EQ(allctr.getNextFreeAddr(), PAGE_SIZE * 3);
  EXPECT_EQ(allctr.getSizeLeft(), memSize - (PAGE_SIZE * 3));
};

TEST(PFATest, AllocateMaximumSize) {
  uint64_t memSize = 1024000000;
  simeng::OS::PageFrameAllocator allctr =
      simeng::OS::PageFrameAllocator(memSize);
  uint64_t addr = allctr.allocate(1024000000);
  EXPECT_EQ(addr, 0);
  EXPECT_EQ(allctr.getNextFreeAddr(), 1024000000);
  EXPECT_EQ(allctr.getSizeLeft(), 0);
};

TEST(PFATest, AllocateUntilExhausted) {
  uint64_t memSize = PAGE_SIZE * 2;
  simeng::OS::PageFrameAllocator allctr =
      simeng::OS::PageFrameAllocator(memSize);
  uint64_t addr = allctr.allocate(PAGE_SIZE);
  EXPECT_EQ(addr, 0);
  addr = allctr.allocate(PAGE_SIZE);
  EXPECT_EQ(addr, PAGE_SIZE);
  EXPECT_EQ(allctr.getSizeLeft(), 0);

  EXPECT_EXIT(
      allctr.allocate(1), ::testing::ExitedWithCode(1),
      "\\[SimEng:PageFrameAllocator\\] Cannot allocate more page frames! "
      "Increase the \\{Memory-Hierarchy\\:\\{DRAM:\\{Size}\\}\\} parameter "
      "in the YAML config file used to run the simulation.");
}

TEST(PFATest, MemorySizeNotPageMultiple) {
  uint64_t memSize = PAGE_SIZE + PAGE_SIZE / 2;
  simeng::OS::PageFrameAllocator allctr =
      simeng::OS::PageFrameAllocator(memSize);
  uint64_t addr = allctr.allocate(PAGE_SIZE);
  EXPECT_EQ(addr, 0);

  EXPECT_EXIT(
      allctr.allocate(PAGE_SIZE), testing::ExitedWithCode(1),
      "\\[SimEng:PageFrameAllocator\\] Cannot allocate more page frames! "
      "Increase the \\{Memory-Hierarchy\\:\\{DRAM:\\{Size}\\}\\} parameter "
      "in the YAML config file used to run the simulation.");
}

TEST(PFATest, AllocateSizeGreaterThanMaxAllocationSize) {
  uint64_t memSize = 1024000000;
  simeng::OS::PageFrameAllocator allctr =
      simeng::OS::PageFrameAllocator(memSize);
  EXPECT_EXIT(
      { allctr.allocate(1025000000); }, ::testing::ExitedWithCode(1),
      "\\[SimEng:PageFrameAllocator\\] Cannot allocate more page frames! "
      "Increase the \\{Memory-Hierarchy\\:\\{DRAM:\\{Size}\\}\\} parameter "
      "in the YAML config file used to run the simulation.");
};

TEST(PFATest, AllocateIntegerOverflow) {
  uint64_t memSize = 1024000000;
  simeng::OS::PageFrameAllocator allctr =
      simeng::OS::PageFrameAllocator(memSize);
  EXPECT_EXIT(
      { allctr.allocate(UINT64_MAX); }, ::testing::ExitedWithCode(1),
      "\\[SimEng:PageFrameAllocator\\] Cannot allocate more page frames! "
      "Increase the \\{Memory-Hierarchy\\:\\{DRAM:\\{Size}\\}\\} parameter "
      "in the YAML config file used to run the simulation.");
}

}  // namespace
