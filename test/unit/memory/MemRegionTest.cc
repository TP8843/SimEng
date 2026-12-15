#include <sys/mman.h>

#include <cerrno>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "gtest/gtest.h"
#include "simeng/OS/Constants.hh"
#include "simeng/OS/Errno.hh"
#include "simeng/OS/MemRegion.hh"
#include "simeng/OS/Vma.hh"

using namespace simeng::OS;
using namespace simeng::OS::syscalls::mmap::flags;
using namespace linux_errno;

namespace {
class MemRegionTest : public testing::Test {
 protected:
  void SetUp() override {
    stack_top_ = 1;
    stack_top_ = stack_top_ << 48;
    stack_size_ = 8 * 1024 * 1024;
    stack_guard_gap_ = (256 << 16);
    stack_end_ = stack_top_ - stack_size_;
    mmap_base_ = stack_end_ - stack_guard_gap_;
    mmap_end_ = PAGE_SIZE;
  }

  /** Creates a MemRegion for testing. */
  void makeRegion(uint64_t heapReservedEnd = 0) {
    ptRemovals_.clear();
    RemovePageTableMappingFn fn = [this](uint64_t vaddr,
                                         size_t size) -> uint64_t {
      ptRemovals_.push_back({vaddr, size});
      return 0;
    };
    memRegion_ = MemRegion{
        mmap_end_,   // initial brk / heap start
        mmap_base_,  // mmap base
        mmap_end_,   // mmap end
        mmap_base_,  // stack guard address
        stack_top_,  // process image size
        fn,         heapReservedEnd,
    };
  }

  /** Maps an anonymous read/write region and checks that it succeeded.
   * Returns the mapped address. Uses EXPECT (not ASSERT) because it returns
   * a value; compare the result in the test to stop on a wrong address. */
  uint64_t map(uint64_t size, uint64_t addr = 0,
               int flags = SIMENG_MAP_PRIVATE) {
    int64_t ret = memRegion_.mmapRegion(addr, size, PROT_READ | PROT_WRITE,
                                        flags, HostFileMMap());
    EXPECT_GE(ret, 0) << "mmapRegion(addr=" << addr << ", size=" << size
                      << ", flags=" << flags << ") failed";
    return ret;
  }

  /** Checks the VMA containing `addr` starts at `start` and has `size`
   * bytes. Use start = 0 and size = 0 to check `addr` is not mapped. */
  void expectVma(uint64_t addr, uint64_t start, uint64_t size) {
    VMA vma = memRegion_.getVMAFromAddr(addr);
    EXPECT_EQ(vma.vmStart_, start) << "VMA containing " << addr;
    EXPECT_EQ(vma.vmSize_, size) << "VMA containing " << addr;
  }

  /** Checks the whole VMA list, in order (lowest address first), against
   * {start, size} pairs. Stops if the number of VMAs differs, so it never
   * iterates past the end of the list. */
  void expectVmaList(
      const std::vector<std::pair<uint64_t, uint64_t>>& expected) {
    const auto& list = memRegion_.getVmaList();
    ASSERT_EQ(list.size(), expected.size());
    auto item = list.begin();
    for (size_t i = 0; i < expected.size(); i++, item++) {
      EXPECT_EQ(item->vmStart_, expected[i].first) << "VMA " << i;
      EXPECT_EQ(item->vmSize_, expected[i].second) << "VMA " << i;
    }
  }

  uint64_t stack_top_;
  uint64_t stack_size_;
  uint64_t stack_end_;
  uint64_t stack_guard_gap_;
  uint64_t mmap_base_;
  uint64_t mmap_end_;

  /** {address, size} of each call to the page table removal callback. */
  std::vector<std::pair<uint64_t, uint64_t>> ptRemovals_;

  MemRegion memRegion_;
};

/** NOTE: Linux would merge adjacent VMA entries when allocating memory.
 *  Currently, SimEng does not merge adjacent VMA entries.
 *  If this changes, the tests will need updated.
 */

TEST_F(MemRegionTest, BrkQueryReturnsCurrent) {
  makeRegion();

  ASSERT_EQ(memRegion_.getBrk(), PAGE_SIZE);
  ASSERT_EQ(memRegion_.updateBrkRegion(0), PAGE_SIZE);
}

TEST_F(MemRegionTest, BrkBelowHeapStartIgnored) {
  makeRegion();
  ASSERT_EQ(memRegion_.getBrk(), PAGE_SIZE);

  testing::internal::CaptureStderr();

  ASSERT_EQ(memRegion_.updateBrkRegion(42), PAGE_SIZE);
  EXPECT_EQ(memRegion_.getBrk(), PAGE_SIZE);
  ASSERT_EQ(memRegion_.getVMASize(), 0);

  std::string str = testing::internal::GetCapturedStderr();
  EXPECT_EQ(str,
            "[SimEng:MemRegion] Attempted to deallocate more memory than "
            "is available to the process heap region.\n");
}

TEST_F(MemRegionTest, BrkGrowAcrossPagesAllocatesNewVMA) {
  makeRegion();
  ASSERT_EQ(memRegion_.getBrk(), PAGE_SIZE);
  ASSERT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE * 2), PAGE_SIZE * 2);
  ASSERT_EQ(memRegion_.getBrk(), PAGE_SIZE * 2);
  ASSERT_EQ(memRegion_.getVMASize(), 1);

  expectVma(PAGE_SIZE, PAGE_SIZE, PAGE_SIZE);
}

TEST_F(MemRegionTest, BrkGrowWithinPageUsesPreviousVMA) {
  makeRegion();
  ASSERT_EQ(memRegion_.getBrk(), PAGE_SIZE);
  ASSERT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE + 1), PAGE_SIZE + 1);
  ASSERT_EQ(memRegion_.getBrk(), PAGE_SIZE + 1);
  ASSERT_EQ(memRegion_.getVMASize(), 1);
  expectVma(PAGE_SIZE, PAGE_SIZE, PAGE_SIZE);

  // Update brk within page, should use previous VMA
  ASSERT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE * 2 - 42), PAGE_SIZE * 2 - 42);
  EXPECT_EQ(memRegion_.getVMASize(), 1);
  expectVma(PAGE_SIZE, PAGE_SIZE, PAGE_SIZE);
}

TEST_F(MemRegionTest, BrkShrinkReleasesPages) {
  makeRegion();
  ASSERT_EQ(memRegion_.getBrk(), PAGE_SIZE);

  // Update brk to new value
  ASSERT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE * 2), PAGE_SIZE * 2);
  ASSERT_EQ(memRegion_.getVMASize(), 1);
  expectVma(PAGE_SIZE, PAGE_SIZE, PAGE_SIZE);

  // Shrink brk, pages should be released
  ASSERT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE), PAGE_SIZE);
  ASSERT_EQ(memRegion_.getVMASize(), 0);
  expectVma(PAGE_SIZE, 0, 0);
}

TEST_F(MemRegionTest, BrkShrinkThenRegrow) {
  makeRegion();
  ASSERT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE), PAGE_SIZE);
  ASSERT_EQ(memRegion_.getVMASize(), 0);

  // Grow brk
  ASSERT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE * 2), PAGE_SIZE * 2);
  ASSERT_EQ(memRegion_.getVMASize(), 1);
  expectVma(PAGE_SIZE, PAGE_SIZE, PAGE_SIZE);

  // Shrink brk
  ASSERT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE), PAGE_SIZE);
  ASSERT_EQ(memRegion_.getVMASize(), 0);
  expectVma(PAGE_SIZE, 0, 0);

  // Regrow brk, pages should be reacquired without failure
  ASSERT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE * 2), PAGE_SIZE * 2);
  ASSERT_EQ(memRegion_.getVMASize(), 1);
  expectVma(PAGE_SIZE, PAGE_SIZE, PAGE_SIZE);
}

TEST_F(MemRegionTest, BrkStopsAtMmapVma) {
  makeRegion();
  // Create mmap region
  map(PAGE_SIZE, PAGE_SIZE * 3, SIMENG_MAP_FIXED);
  ASSERT_EQ(memRegion_.getVMASize(), 1);

  // Grow brk, should allow update up to mmap region
  ASSERT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE * 2), PAGE_SIZE * 2);
  ASSERT_EQ(memRegion_.getVMASize(), 2);

  // Test boundary conditions
  ASSERT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE * 3), PAGE_SIZE * 3);
  ASSERT_EQ(memRegion_.getVMASize(), 3);

  // Should not allow growth through mmap region
  ASSERT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE * 4), PAGE_SIZE * 3);
  ASSERT_EQ(memRegion_.getVMASize(), 3);
}

TEST_F(MemRegionTest, BrkGrowPastMmapBase) {
  makeRegion();

  // Can grow right up to mmap base
  ASSERT_EQ(memRegion_.updateBrkRegion(mmap_base_), mmap_base_);
  ASSERT_EQ(memRegion_.getVMASize(), 1);

  testing::internal::CaptureStderr();

  // Growth beyond mmap base is refused: current brk is returned
  ASSERT_EQ(memRegion_.updateBrkRegion(mmap_base_ + PAGE_SIZE), mmap_base_);
  ASSERT_EQ(memRegion_.getVMASize(), 1);

  // Should print warning to stderr
  std::string str = testing::internal::GetCapturedStderr();
  EXPECT_EQ(str,
            "[SimEng:MemRegion] Attempting to increase program break "
            "beyond stack guard gap.\n");
}

TEST_F(MemRegionTest, BrkWithinReservedHeap) {
  makeRegion(PAGE_SIZE * 3);
  ASSERT_EQ(memRegion_.getBrk(), PAGE_SIZE);
  ASSERT_EQ(memRegion_.getVMASize(), 0);

  // Can grow within reserved heap with no new VMA
  ASSERT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE * 2), PAGE_SIZE * 2);
  EXPECT_EQ(memRegion_.getVMASize(), 0);

  // Only creates a new VMA when exceeding reserved heap size
  EXPECT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE * 4), PAGE_SIZE * 4);
  EXPECT_EQ(memRegion_.getVMASize(), 1);
  expectVma(PAGE_SIZE * 3, PAGE_SIZE * 3, PAGE_SIZE);
}

TEST_F(MemRegionTest, BrkShrinkToReservedHeap) {
  makeRegion(PAGE_SIZE * 3);

  ASSERT_EQ(memRegion_.getBrk(), PAGE_SIZE);
  ASSERT_EQ(memRegion_.getVMASize(), 0);

  // Only creates a new VMA when exceeding reserved heap size
  EXPECT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE * 4), PAGE_SIZE * 4);
  EXPECT_EQ(memRegion_.getVMASize(), 1);
  expectVma(PAGE_SIZE * 3, PAGE_SIZE * 3, PAGE_SIZE);

  ptRemovals_.clear();

  EXPECT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE * 2), PAGE_SIZE * 2);
  EXPECT_EQ(memRegion_.getVMASize(), 0);

  // Only removes VMA above the reserved heap size
  ASSERT_EQ(ptRemovals_.size(), 1);
  EXPECT_EQ(ptRemovals_[0].first, PAGE_SIZE * 3);
  EXPECT_EQ(ptRemovals_[0].second, PAGE_SIZE);
}

TEST_F(MemRegionTest, BrkBeyondStackGuard) {
  makeRegion();

  uint64_t oldBrk = memRegion_.getBrk();

  ASSERT_EQ(memRegion_.updateBrkRegion(UINT64_MAX), oldBrk);
  EXPECT_EQ(memRegion_.getVMASize(), 0);
  EXPECT_EQ(memRegion_.getBrk(), oldBrk);
}

TEST_F(MemRegionTest, BrkShrinkBetweenPages) {
  makeRegion();

  uint64_t oldBrk = memRegion_.getBrk();

  ASSERT_EQ(memRegion_.updateBrkRegion(oldBrk + PAGE_SIZE * 4),
            oldBrk + PAGE_SIZE * 4);
  EXPECT_EQ(memRegion_.getVMASize(), 1);
  EXPECT_EQ(memRegion_.getBrk(), oldBrk + PAGE_SIZE * 4);

  expectVma(oldBrk, oldBrk, PAGE_SIZE * 4);

  ptRemovals_.clear();

  // VMA should be reduced to the up aligned value of brk
  ASSERT_EQ(memRegion_.updateBrkRegion(oldBrk + PAGE_SIZE * 2 + 1),
            oldBrk + PAGE_SIZE * 2 + 1);
  EXPECT_EQ(memRegion_.getVMASize(), 1);
  EXPECT_EQ(memRegion_.getBrk(), oldBrk + PAGE_SIZE * 2 + 1);
  expectVma(oldBrk, oldBrk, PAGE_SIZE * 3);

  ASSERT_EQ(ptRemovals_.size(), 1);
  EXPECT_EQ(ptRemovals_[0].first, oldBrk + PAGE_SIZE * 3);
  EXPECT_EQ(ptRemovals_[0].second, PAGE_SIZE);
}

TEST_F(MemRegionTest, BrkShrinkAcrossMultipleVmas) {
  makeRegion();

  uint64_t oldBrk = memRegion_.getBrk();

  ASSERT_EQ(memRegion_.updateBrkRegion(oldBrk + PAGE_SIZE), oldBrk + PAGE_SIZE);
  EXPECT_EQ(memRegion_.getVMASize(), 1);
  EXPECT_EQ(memRegion_.getBrk(), oldBrk + PAGE_SIZE);

  ASSERT_EQ(memRegion_.updateBrkRegion(oldBrk + PAGE_SIZE * 2),
            oldBrk + PAGE_SIZE * 2);
  EXPECT_EQ(memRegion_.getVMASize(), 2);
  EXPECT_EQ(memRegion_.getBrk(), oldBrk + PAGE_SIZE * 2);

  ASSERT_EQ(memRegion_.updateBrkRegion(oldBrk + PAGE_SIZE * 3),
            oldBrk + PAGE_SIZE * 3);
  EXPECT_EQ(memRegion_.getVMASize(), 3);
  EXPECT_EQ(memRegion_.getBrk(), oldBrk + PAGE_SIZE * 3);

  expectVmaList({
      {oldBrk, PAGE_SIZE},
      {oldBrk + PAGE_SIZE, PAGE_SIZE},
      {oldBrk + PAGE_SIZE * 2, PAGE_SIZE},
  });

  ptRemovals_.clear();

  ASSERT_EQ(memRegion_.updateBrkRegion(oldBrk + PAGE_SIZE), oldBrk + PAGE_SIZE);
  EXPECT_EQ(memRegion_.getVMASize(), 1);
  EXPECT_EQ(memRegion_.getBrk(), oldBrk + PAGE_SIZE);

  ASSERT_EQ(ptRemovals_.size(), 1);
  EXPECT_EQ(ptRemovals_[0].first, oldBrk + PAGE_SIZE);
  EXPECT_EQ(ptRemovals_[0].second, PAGE_SIZE * 2);

  expectVmaList({
      {oldBrk, PAGE_SIZE},
  });
}

TEST_F(MemRegionTest, BrkShrinkWithinPage) {
  makeRegion();

  uint64_t oldBrk = memRegion_.getBrk();
  ASSERT_EQ(memRegion_.updateBrkRegion(oldBrk + PAGE_SIZE * 2),
            oldBrk + PAGE_SIZE * 2);
  EXPECT_EQ(memRegion_.getVMASize(), 1);
  EXPECT_EQ(memRegion_.getBrk(), oldBrk + PAGE_SIZE * 2);

  ptRemovals_.clear();

  ASSERT_EQ(memRegion_.updateBrkRegion(oldBrk + PAGE_SIZE * 2 - 10),
            oldBrk + PAGE_SIZE * 2 - 10);
  EXPECT_EQ(memRegion_.getVMASize(), 1);
  EXPECT_EQ(memRegion_.getBrk(), oldBrk + PAGE_SIZE * 2 - 10);

  // No page table removals should occur when shrinking the BRK within a page
  ASSERT_EQ(ptRemovals_.size(), 0);
}

TEST_F(MemRegionTest, MmapRegionNoStartAddr) {
  makeRegion();

  uint64_t addr = map(PAGE_SIZE);
  EXPECT_EQ(addr, mmap_base_ - PAGE_SIZE);
  expectVma(addr, addr, PAGE_SIZE);
}

TEST_F(MemRegionTest, MultipleMmapRegionNoStartAddr) {
  makeRegion();

  EXPECT_EQ(map(PAGE_SIZE), mmap_base_ - PAGE_SIZE);
  expectVma(mmap_base_ - PAGE_SIZE, mmap_base_ - PAGE_SIZE, PAGE_SIZE);

  EXPECT_EQ(map(PAGE_SIZE * 2), mmap_base_ - PAGE_SIZE * 3);
  expectVma(mmap_base_ - PAGE_SIZE * 3, mmap_base_ - PAGE_SIZE * 3,
            PAGE_SIZE * 2);

  // Check that mmapRegion rounds up to the nearest page size
  EXPECT_EQ(map(PAGE_SIZE * 2 + 1), mmap_base_ - PAGE_SIZE * 6);
  expectVma(mmap_base_ - PAGE_SIZE * 6, mmap_base_ - PAGE_SIZE * 6,
            PAGE_SIZE * 3);
}

TEST_F(MemRegionTest, MmapRegionValidStartAddrHint) {
  makeRegion();

  EXPECT_EQ(map(PAGE_SIZE * 2), mmap_base_ - PAGE_SIZE * 2);
  expectVma(mmap_base_ - PAGE_SIZE * 2, mmap_base_ - PAGE_SIZE * 2,
            PAGE_SIZE * 2);

  // Test giving an address hint to a valid address
  EXPECT_EQ(map(PAGE_SIZE * 3, mmap_base_ - PAGE_SIZE * 10),
            mmap_base_ - PAGE_SIZE * 10);
  expectVma(mmap_base_ - PAGE_SIZE * 10, mmap_base_ - PAGE_SIZE * 10,
            PAGE_SIZE * 3);
}

TEST_F(MemRegionTest, MmapRegionOverlappingStartAddrHint) {
  makeRegion();

  EXPECT_EQ(map(PAGE_SIZE * 2), mmap_base_ - PAGE_SIZE * 2);
  expectVma(mmap_base_ - PAGE_SIZE * 2, mmap_base_ - PAGE_SIZE * 2,
            PAGE_SIZE * 2);

  // Test giving an address hint to an already allocated address. Should
  // fall back to default
  EXPECT_EQ(map(PAGE_SIZE * 3, mmap_base_ - PAGE_SIZE),
            mmap_base_ - PAGE_SIZE * 5);
  expectVma(mmap_base_ - PAGE_SIZE * 5, mmap_base_ - PAGE_SIZE * 5,
            PAGE_SIZE * 3);
}

TEST_F(MemRegionTest, MmapRegionUnalignedStartAddrHint) {
  makeRegion();

  // Test giving an unaligned address hint. Should round up to the nearest
  // page boundary.
  EXPECT_EQ(map(PAGE_SIZE * 2, mmap_base_ - PAGE_SIZE * 6 + 1),
            mmap_base_ - PAGE_SIZE * 5);
  expectVma(mmap_base_ - PAGE_SIZE * 5, mmap_base_ - PAGE_SIZE * 5,
            PAGE_SIZE * 2);
}

TEST_F(MemRegionTest, MmapRegionOutOfBoundsStartAddrHint) {
  makeRegion();

  // Test giving an address hint to an out of bounds address. Should fall
  // back to default
  EXPECT_EQ(map(PAGE_SIZE * 3, stack_end_ - PAGE_SIZE),
            mmap_base_ - PAGE_SIZE * 3);
  expectVma(mmap_base_ - PAGE_SIZE * 3, mmap_base_ - PAGE_SIZE * 3,
            PAGE_SIZE * 3);
}

TEST_F(MemRegionTest, MmapRegionStartAddrOutOfBoundsFixed) {
  makeRegion();

  EXPECT_EQ(map(PAGE_SIZE * 2), mmap_base_ - PAGE_SIZE * 2);
  expectVma(mmap_base_ - PAGE_SIZE * 2, mmap_base_ - PAGE_SIZE * 2,
            PAGE_SIZE * 2);

  testing::internal::CaptureStderr();

  // Test giving a fixed address to an invalid address. Should return a
  // negative error code and print to stderr.
  int64_t ret =
      memRegion_.mmapRegion(stack_top_, PAGE_SIZE * 3, PROT_READ | PROT_WRITE,
                            SIMENG_MAP_FIXED, HostFileMMap());
  ASSERT_LT(ret, 0);

  std::string str = testing::internal::GetCapturedStderr();
  EXPECT_EQ(
      str,
      "[SimEng:MemRegion] Addr and length argument specified with MAP_FIXED "
      "flag to the mmap call exceeds virtual address space size available to "
      "the process.\n");
}

TEST_F(MemRegionTest, MmapFixedEndsAtStackTop) {
  makeRegion();

  // Should pass as range is just within boundary
  EXPECT_EQ(map(PAGE_SIZE * 2, stack_top_ - PAGE_SIZE * 2, SIMENG_MAP_FIXED),
            stack_top_ - PAGE_SIZE * 2);

  expectVma(stack_top_ - PAGE_SIZE * 2, stack_top_ - PAGE_SIZE * 2,
            PAGE_SIZE * 2);
}

TEST_F(MemRegionTest, MmapFixedFailsBeyondStackTop) {
  makeRegion();

  // Should fail as range is just past boundary
  int64_t retAddr = memRegion_.mmapRegion(stack_top_ - PAGE_SIZE, PAGE_SIZE * 2,
                                          PROT_READ | PROT_WRITE,
                                          SIMENG_MAP_FIXED, HostFileMMap());

  EXPECT_EQ(retAddr, -LINUX_ENOMEM);

  EXPECT_EQ(memRegion_.getVMASize(), 0);
}

TEST_F(MemRegionTest, MmapRegionAt0) {
  makeRegion();

  // Should pass as required to insert program into memory
  // This is guarded with SyscallHandler
  EXPECT_EQ(map(PAGE_SIZE * 2, 0, SIMENG_MAP_FIXED), 0);

  expectVma(0, 0, PAGE_SIZE * 2);
}

TEST_F(MemRegionTest, MmapRegionStartAddrOverlappingFixed) {
  makeRegion();

  EXPECT_EQ(map(PAGE_SIZE * 2), mmap_base_ - PAGE_SIZE * 2);
  expectVma(mmap_base_ - PAGE_SIZE * 2, mmap_base_ - PAGE_SIZE * 2,
            PAGE_SIZE * 2);

  // Test giving a fixed address that overlaps with an existing allocation.
  // Should overwrite the overlapping area of the existing allocation.
  EXPECT_EQ(map(PAGE_SIZE * 3, mmap_base_ - PAGE_SIZE * 4, SIMENG_MAP_FIXED),
            mmap_base_ - PAGE_SIZE * 4);
  expectVma(mmap_base_ - PAGE_SIZE * 2, mmap_base_ - PAGE_SIZE * 4,
            PAGE_SIZE * 3);

  // Existing allocation should be cut off where the new allocation ends
  expectVma(mmap_base_ - PAGE_SIZE, mmap_base_ - PAGE_SIZE, PAGE_SIZE);
}

TEST_F(MemRegionTest, MmapRegionBetweenVmas) {
  makeRegion();

  EXPECT_EQ(map(PAGE_SIZE, mmap_base_ - PAGE_SIZE * 16, SIMENG_MAP_FIXED),
            mmap_base_ - PAGE_SIZE * 16);
  expectVma(mmap_base_ - PAGE_SIZE * 16, mmap_base_ - PAGE_SIZE * 16,
            PAGE_SIZE);

  EXPECT_EQ(map(PAGE_SIZE, mmap_base_ - PAGE_SIZE, SIMENG_MAP_FIXED),
            mmap_base_ - PAGE_SIZE);
  expectVma(mmap_base_ - PAGE_SIZE, mmap_base_ - PAGE_SIZE, PAGE_SIZE);

  // Map a region between the previous two VMA regions
  EXPECT_EQ(map(PAGE_SIZE, mmap_base_ - PAGE_SIZE * 4, SIMENG_MAP_FIXED),
            mmap_base_ - PAGE_SIZE * 4);
  expectVma(mmap_base_ - PAGE_SIZE * 4, mmap_base_ - PAGE_SIZE * 4, PAGE_SIZE);
}

TEST_F(MemRegionTest, MmapHintCrossesMmapBase) {
  makeRegion();

  // Should fallback to mmap_base_ - PAGE_SIZE * 2
  EXPECT_EQ(map(PAGE_SIZE * 2, mmap_base_ - PAGE_SIZE, SIMENG_MAP_PRIVATE),
            mmap_base_ - PAGE_SIZE * 2);
}

TEST_F(MemRegionTest, MmapHintIntegerOverflow) {
  makeRegion();

  // Should fallback to mmap_base_ - PAGE_SIZE * 2
  EXPECT_EQ(map(PAGE_SIZE * 2, UINT64_MAX - 10, SIMENG_MAP_PRIVATE),
            mmap_base_ - PAGE_SIZE * 2);
}

TEST_F(MemRegionTest, MmapFixedIntegerOverflow) {
  makeRegion();

  testing::internal::CaptureStderr();

  // Highest page aligned address
  // Test for overflow when calculating addr + size
  int64_t ret = memRegion_.mmapRegion(0xffffffffffff0000ull, PAGE_SIZE * 2,
                                      PROT_READ | PROT_WRITE, SIMENG_MAP_FIXED,
                                      HostFileMMap());
  EXPECT_EQ(ret, -LINUX_ENOMEM);
  EXPECT_EQ(memRegion_.getVMASize(), 0);

  std::string str = testing::internal::GetCapturedStderr();
  EXPECT_EQ(
      str,
      "[SimEng:MemRegion] Addr and length argument specified with MAP_FIXED "
      "flag to the mmap call exceeds virtual address space size available to "
      "the process.\n");
}

TEST_F(MemRegionTest, MmapFixedAlwaysCallsRemovePageTableMapping) {
  makeRegion();

  int64_t retAddr = memRegion_.mmapRegion(mmap_base_ - PAGE_SIZE * 16,
                                          PAGE_SIZE, PROT_READ | PROT_WRITE,
                                          SIMENG_MAP_FIXED, HostFileMMap());
  EXPECT_EQ(retAddr, mmap_base_ - PAGE_SIZE * 16);
  EXPECT_EQ(memRegion_.getVMASize(), 1);

  ASSERT_EQ(ptRemovals_.size(), 1);
  EXPECT_EQ(ptRemovals_[0].first, mmap_base_ - PAGE_SIZE * 16);
  EXPECT_EQ(ptRemovals_[0].second, PAGE_SIZE);
}

TEST_F(MemRegionTest, MmapRegionFullLeavesListUnchanged) {
  makeRegion();

  ASSERT_EQ(map(PAGE_SIZE, 0, SIMENG_MAP_FIXED), 0);
  ASSERT_EQ(map(PAGE_SIZE * 2, PAGE_SIZE, SIMENG_MAP_FIXED), PAGE_SIZE);

  ASSERT_EQ(map(mmap_base_ - PAGE_SIZE * 3, PAGE_SIZE * 3), PAGE_SIZE * 3);
  EXPECT_EQ(memRegion_.getVMASize(), 3);

  std::vector<std::pair<uint64_t, uint64_t>> full = {
      {0, PAGE_SIZE},
      {PAGE_SIZE, PAGE_SIZE * 2},
      {PAGE_SIZE * 3, mmap_base_ - PAGE_SIZE * 3}};

  expectVmaList(full);

  // Mmap region now full. This should fail and return -LINUX_ENOMEM
  int64_t retAddr =
      memRegion_.mmapRegion(0, PAGE_SIZE * 2, PROT_READ | PROT_WRITE,
                            SIMENG_MAP_PRIVATE, HostFileMMap());
  EXPECT_EQ(retAddr, -LINUX_ENOMEM);
  EXPECT_EQ(memRegion_.getVMASize(), 3);
  expectVmaList(full);
}

TEST_F(MemRegionTest, MmapRegionWithLength0) {
  makeRegion();

  int64_t retAddr = memRegion_.mmapRegion(0, 0, PROT_READ | PROT_WRITE,
                                          SIMENG_MAP_PRIVATE, HostFileMMap());
  EXPECT_EQ(retAddr, -LINUX_EINVAL);
  EXPECT_EQ(memRegion_.getVMASize(), 0);
}

TEST_F(MemRegionTest, MmapRegionStackSkippedWithNoHeap) {
  makeRegion();

  // Add stack allocation
  ASSERT_GT(map(stack_size_, stack_end_, SIMENG_MAP_FIXED), 0);

  // Stack allocation should be ignored, and mmap region should be placed below
  // mmap base instead
  EXPECT_EQ(map(PAGE_SIZE * 2), mmap_base_ - PAGE_SIZE * 2);

  expectVmaList(
      {{mmap_base_ - PAGE_SIZE * 2, PAGE_SIZE * 2}, {stack_end_, stack_size_}});
}

TEST_F(MemRegionTest, MmapRegionStackSkippedWithHeap) {
  makeRegion();

  // Add heap allocation
  uint64_t oldBrk = memRegion_.getBrk();
  ASSERT_EQ(memRegion_.updateBrkRegion(oldBrk + PAGE_SIZE), oldBrk + PAGE_SIZE);

  // Add stack allocation
  ASSERT_GT(map(stack_size_, stack_end_, SIMENG_MAP_FIXED), 0);

  // Stack allocation should be ignored, and mmap region should be placed below
  // mmap base instead
  EXPECT_EQ(map(PAGE_SIZE * 2), mmap_base_ - PAGE_SIZE * 2);

  expectVmaList({{oldBrk, PAGE_SIZE},
                 {mmap_base_ - PAGE_SIZE * 2, PAGE_SIZE * 2},
                 {stack_end_, stack_size_}});
}

TEST_F(MemRegionTest, MmapRegionHeapSkipped) {
  makeRegion();
  uint64_t oldBrk = memRegion_.getBrk();

  // Add heap allocation
  ASSERT_EQ(memRegion_.updateBrkRegion(oldBrk + PAGE_SIZE), oldBrk + PAGE_SIZE);

  // Heap allocation should be ignored, and mmap region should be placed below
  // mmap base instead
  EXPECT_EQ(map(PAGE_SIZE * 2), mmap_base_ - PAGE_SIZE * 2);
  EXPECT_EQ(memRegion_.getVMASize(), 2);
}

TEST_F(MemRegionTest, MmapFixedUnaligned) {
  makeRegion();

  testing::internal::CaptureStderr();

  EXPECT_LT(memRegion_.mmapRegion(mmap_base_ - PAGE_SIZE + 2, PAGE_SIZE, 0,
                                  SIMENG_MAP_FIXED, HostFileMMap()),
            0);

  std::string str = testing::internal::GetCapturedStderr();
  EXPECT_EQ(str,
            "[SimEng:MemRegion] Addr argument specified with MAP_FIXED flag to "
            "the mmap call is not page aligned.\n");
}

TEST_F(MemRegionTest, UnmapFileBackedMiddleOfFile) {
  makeRegion();

  std::vector<char> buf(PAGE_SIZE * 3, 2);

  HostFileMMap hfmmap(3, buf.data(), buf.data(), buf.size(), buf.size(), 0);

  int64_t retAddr =
      memRegion_.mmapRegion(0, PAGE_SIZE * 3, 0, SIMENG_MAP_PRIVATE, hfmmap);
  ASSERT_EQ(retAddr, mmap_base_ - PAGE_SIZE * 3);
  ASSERT_TRUE(memRegion_.getVMAFromAddr(retAddr).hasFile());

  ASSERT_EQ(memRegion_.unmapRegion(mmap_base_ - PAGE_SIZE * 2, PAGE_SIZE),
            PAGE_SIZE);
  expectVmaList({{mmap_base_ - PAGE_SIZE * 3, PAGE_SIZE},
                 {mmap_base_ - PAGE_SIZE, PAGE_SIZE}});

  VMA low = memRegion_.getVMAFromAddr(mmap_base_ - PAGE_SIZE * 3);
  EXPECT_TRUE(low.hasFile());
  EXPECT_EQ(low.getFileBuf(), buf.data());
  EXPECT_EQ(low.getFileSize(), PAGE_SIZE);

  VMA high = memRegion_.getVMAFromAddr(mmap_base_ - PAGE_SIZE);
  EXPECT_TRUE(high.hasFile());
  EXPECT_EQ(high.getFileBuf(), buf.data() + PAGE_SIZE * 2);
  EXPECT_EQ(high.getFileSize(), PAGE_SIZE);
}

TEST_F(MemRegionTest, UnmapFileBackedShortFile) {
  makeRegion();

  std::vector<char> buf(PAGE_SIZE, 2);

  HostFileMMap hfmmap(3, buf.data(), buf.data(), buf.size(), buf.size(), 0);

  int64_t retAddr =
      memRegion_.mmapRegion(0, PAGE_SIZE * 3, 0, SIMENG_MAP_PRIVATE, hfmmap);
  ASSERT_EQ(retAddr, mmap_base_ - PAGE_SIZE * 3);
  ASSERT_TRUE(memRegion_.getVMAFromAddr(retAddr).hasFile());

  ASSERT_EQ(memRegion_.unmapRegion(mmap_base_ - PAGE_SIZE * 3, PAGE_SIZE),
            PAGE_SIZE);
  expectVmaList({{mmap_base_ - PAGE_SIZE * 2, PAGE_SIZE * 2}});

  // Area that contained the file has been unmapped
  VMA vma = memRegion_.getVMAFromAddr(mmap_base_ - PAGE_SIZE * 2);
  EXPECT_FALSE(vma.hasFile());
  EXPECT_EQ(vma.getFileBuf(), nullptr);
  EXPECT_EQ(vma.getFileSize(), 0);
}

TEST_F(MemRegionTest, UnmapCallsRemovePageTableMapping) {
  makeRegion();

  uint64_t addr = map(PAGE_SIZE);
  EXPECT_EQ(addr, mmap_base_ - PAGE_SIZE);
  EXPECT_EQ(memRegion_.getVMASize(), 1);

  VMA vma = memRegion_.getVMAHead();
  EXPECT_EQ(vma.vmStart_, mmap_base_ - PAGE_SIZE);
  EXPECT_EQ(vma.vmSize_, PAGE_SIZE);

  ASSERT_EQ(ptRemovals_.size(), 0);

  // Unmap the VMA head
  EXPECT_EQ(memRegion_.unmapRegion(addr, PAGE_SIZE), PAGE_SIZE);

  ASSERT_EQ(ptRemovals_.size(), 1);
  EXPECT_EQ(ptRemovals_[0].first, mmap_base_ - PAGE_SIZE);
  EXPECT_EQ(ptRemovals_[0].second, PAGE_SIZE);
}

TEST_F(MemRegionTest, UnmapUnalignedDoesNotCallRemovePageTableMapping) {
  makeRegion();

  testing::internal::CaptureStdout();

  uint64_t addr = map(PAGE_SIZE);
  EXPECT_EQ(addr, mmap_base_ - PAGE_SIZE);
  EXPECT_EQ(memRegion_.getVMASize(), 1);

  VMA vma = memRegion_.getVMAHead();
  EXPECT_EQ(vma.vmStart_, mmap_base_ - PAGE_SIZE);
  EXPECT_EQ(vma.vmSize_, PAGE_SIZE);

  std::string _ = testing::internal::GetCapturedStdout();

  ASSERT_EQ(ptRemovals_.size(), 0);

  // Invalid call should not call removePTMapping_
  EXPECT_EQ(memRegion_.unmapRegion(mmap_base_ - PAGE_SIZE - 2, PAGE_SIZE),
            -LINUX_EINVAL);
  ASSERT_EQ(ptRemovals_.size(), 0);
}

TEST_F(MemRegionTest, UnmapUnallocatedCallsRemovePageTableMapping) {
  makeRegion();

  uint64_t addr = map(PAGE_SIZE);
  EXPECT_EQ(addr, mmap_base_ - PAGE_SIZE);
  EXPECT_EQ(memRegion_.getVMASize(), 1);

  VMA vma = memRegion_.getVMAHead();
  EXPECT_EQ(vma.vmStart_, mmap_base_ - PAGE_SIZE);
  EXPECT_EQ(vma.vmSize_, PAGE_SIZE);

  ASSERT_EQ(ptRemovals_.size(), 0);

  // Valid call to unmapped region should still call removePTMapping_
  EXPECT_EQ(memRegion_.unmapRegion(mmap_base_ - PAGE_SIZE * 16, PAGE_SIZE * 2),
            0);
  ASSERT_EQ(ptRemovals_.size(), 1);
  EXPECT_EQ(ptRemovals_[0].first, mmap_base_ - PAGE_SIZE * 16);
  EXPECT_EQ(ptRemovals_[0].second, PAGE_SIZE * 2);
}

TEST_F(MemRegionTest, UnmapVmaHead) {
  makeRegion();

  uint64_t addr = map(PAGE_SIZE);
  EXPECT_EQ(addr, mmap_base_ - PAGE_SIZE);
  EXPECT_EQ(memRegion_.getVMASize(), 1);

  VMA vma = memRegion_.getVMAHead();
  EXPECT_EQ(vma.vmStart_, mmap_base_ - PAGE_SIZE);
  EXPECT_EQ(vma.vmSize_, PAGE_SIZE);

  // Unmap the VMA head
  EXPECT_EQ(memRegion_.unmapRegion(addr, PAGE_SIZE), PAGE_SIZE);
  EXPECT_EQ(memRegion_.getVMASize(), 0);
  EXPECT_EQ(memRegion_.getVMAHead().vmStart_, 0);
  EXPECT_EQ(memRegion_.getVMAHead().vmSize_, 0);
}

TEST_F(MemRegionTest, UnmapMultipleFullVmas) {
  makeRegion();

  EXPECT_EQ(map(PAGE_SIZE), mmap_base_ - PAGE_SIZE);
  EXPECT_EQ(memRegion_.getVMASize(), 1);

  uint64_t addr = map(PAGE_SIZE);
  EXPECT_EQ(addr, mmap_base_ - PAGE_SIZE * 2);
  EXPECT_EQ(memRegion_.getVMASize(), 2);

  // Unmap both above mapped regions
  EXPECT_EQ(memRegion_.unmapRegion(addr, PAGE_SIZE * 2), PAGE_SIZE * 2);
  EXPECT_EQ(memRegion_.getVMASize(), 0);
  EXPECT_EQ(memRegion_.getVMAHead().vmStart_, 0);
  EXPECT_EQ(memRegion_.getVMAHead().vmSize_, 0);
}

TEST_F(MemRegionTest, UnmapPartialVma) {
  makeRegion();

  uint64_t addr = map(PAGE_SIZE * 2);
  EXPECT_EQ(addr, mmap_base_ - PAGE_SIZE * 2);
  EXPECT_EQ(memRegion_.getVMASize(), 1);

  // Unmap half of above mapped region
  EXPECT_EQ(memRegion_.unmapRegion(addr, PAGE_SIZE), PAGE_SIZE);
  EXPECT_EQ(memRegion_.getVMASize(), 1);
  EXPECT_EQ(memRegion_.getVMAHead().vmStart_, mmap_base_ - PAGE_SIZE);
  EXPECT_EQ(memRegion_.getVMAHead().vmSize_, PAGE_SIZE);
}

TEST_F(MemRegionTest, UnmapBetweenTwoVmas) {
  makeRegion();

  EXPECT_EQ(map(PAGE_SIZE * 2), mmap_base_ - PAGE_SIZE * 2);
  EXPECT_EQ(memRegion_.getVMASize(), 1);

  EXPECT_EQ(map(PAGE_SIZE * 2), mmap_base_ - PAGE_SIZE * 4);
  EXPECT_EQ(memRegion_.getVMASize(), 2);

  // Unmap between both above mapped regions
  EXPECT_EQ(memRegion_.unmapRegion(mmap_base_ - PAGE_SIZE * 3, PAGE_SIZE * 2),
            PAGE_SIZE * 2);
  EXPECT_EQ(memRegion_.getVMASize(), 2);

  expectVma(mmap_base_ - PAGE_SIZE * 4, mmap_base_ - PAGE_SIZE * 4, PAGE_SIZE);
  expectVma(mmap_base_ - PAGE_SIZE, mmap_base_ - PAGE_SIZE, PAGE_SIZE);
}

TEST_F(MemRegionTest, UnmapVmaFromMiddle) {
  makeRegion();

  EXPECT_EQ(map(PAGE_SIZE), mmap_base_ - PAGE_SIZE);
  EXPECT_EQ(map(PAGE_SIZE), mmap_base_ - PAGE_SIZE * 2);
  EXPECT_EQ(map(PAGE_SIZE), mmap_base_ - PAGE_SIZE * 3);
  EXPECT_EQ(memRegion_.getVMASize(), 3);

  EXPECT_EQ(memRegion_.unmapRegion(mmap_base_ - PAGE_SIZE * 2, PAGE_SIZE),
            PAGE_SIZE);
  expectVmaList({{mmap_base_ - PAGE_SIZE * 3, PAGE_SIZE},
                 {mmap_base_ - PAGE_SIZE, PAGE_SIZE}});
}

TEST_F(MemRegionTest, UnmapContainedVmaAndOverlapStart) {
  makeRegion();

  EXPECT_EQ(map(PAGE_SIZE * 2), mmap_base_ - PAGE_SIZE * 2);
  expectVma(mmap_base_ - PAGE_SIZE * 2, mmap_base_ - PAGE_SIZE * 2,
            PAGE_SIZE * 2);
  EXPECT_EQ(map(PAGE_SIZE), mmap_base_ - PAGE_SIZE * 3);
  EXPECT_EQ(map(PAGE_SIZE), mmap_base_ - PAGE_SIZE * 4);

  EXPECT_EQ(memRegion_.unmapRegion(mmap_base_ - PAGE_SIZE * 3, PAGE_SIZE * 2),
            PAGE_SIZE * 2);
  expectVmaList({{mmap_base_ - PAGE_SIZE * 4, PAGE_SIZE},
                 {mmap_base_ - PAGE_SIZE, PAGE_SIZE}});
}

TEST_F(MemRegionTest, UnmapTrimsEndAndRemovesNext) {
  makeRegion();

  EXPECT_EQ(map(PAGE_SIZE), mmap_base_ - PAGE_SIZE);
  expectVma(mmap_base_ - PAGE_SIZE, mmap_base_ - PAGE_SIZE, PAGE_SIZE);
  EXPECT_EQ(map(PAGE_SIZE * 2), mmap_base_ - PAGE_SIZE * 3);
  expectVma(mmap_base_ - PAGE_SIZE * 3, mmap_base_ - PAGE_SIZE * 3,
            PAGE_SIZE * 2);
  EXPECT_EQ(map(PAGE_SIZE), mmap_base_ - PAGE_SIZE * 4);

  EXPECT_EQ(memRegion_.unmapRegion(mmap_base_ - PAGE_SIZE * 2, PAGE_SIZE * 2),
            PAGE_SIZE * 2);
  expectVmaList({{mmap_base_ - PAGE_SIZE * 4, PAGE_SIZE},
                 {mmap_base_ - PAGE_SIZE * 3, PAGE_SIZE}});
}

TEST_F(MemRegionTest, UnmapWithinMiddle) {
  makeRegion();

  EXPECT_EQ(map(PAGE_SIZE), mmap_base_ - PAGE_SIZE);
  EXPECT_EQ(map(PAGE_SIZE * 3), mmap_base_ - PAGE_SIZE * 4);
  EXPECT_EQ(map(PAGE_SIZE), mmap_base_ - PAGE_SIZE * 5);

  EXPECT_EQ(memRegion_.unmapRegion(mmap_base_ - PAGE_SIZE * 3, PAGE_SIZE),
            PAGE_SIZE);
  expectVmaList({{mmap_base_ - PAGE_SIZE * 5, PAGE_SIZE},
                 {mmap_base_ - PAGE_SIZE * 4, PAGE_SIZE},
                 {mmap_base_ - PAGE_SIZE * 2, PAGE_SIZE},
                 {mmap_base_ - PAGE_SIZE, PAGE_SIZE}});
}

TEST_F(MemRegionTest, UnmapContainsEnd) {
  makeRegion();

  EXPECT_EQ(map(PAGE_SIZE), mmap_base_ - PAGE_SIZE);
  EXPECT_EQ(map(PAGE_SIZE * 2), mmap_base_ - PAGE_SIZE * 3);
  EXPECT_EQ(map(PAGE_SIZE), mmap_base_ - PAGE_SIZE * 4);

  EXPECT_EQ(memRegion_.unmapRegion(mmap_base_ - PAGE_SIZE * 2, PAGE_SIZE),
            PAGE_SIZE);
  expectVmaList({{mmap_base_ - PAGE_SIZE * 4, PAGE_SIZE},
                 {mmap_base_ - PAGE_SIZE * 3, PAGE_SIZE},
                 {mmap_base_ - PAGE_SIZE, PAGE_SIZE}});
}

TEST_F(MemRegionTest, UnmapContainsStart) {
  makeRegion();

  EXPECT_EQ(map(PAGE_SIZE), mmap_base_ - PAGE_SIZE);
  EXPECT_EQ(map(PAGE_SIZE * 2), mmap_base_ - PAGE_SIZE * 3);
  EXPECT_EQ(map(PAGE_SIZE), mmap_base_ - PAGE_SIZE * 4);

  EXPECT_EQ(memRegion_.unmapRegion(mmap_base_ - PAGE_SIZE * 3, PAGE_SIZE),
            PAGE_SIZE);
  expectVmaList({{mmap_base_ - PAGE_SIZE * 4, PAGE_SIZE},
                 {mmap_base_ - PAGE_SIZE * 2, PAGE_SIZE},
                 {mmap_base_ - PAGE_SIZE, PAGE_SIZE}});
}

TEST_F(MemRegionTest, UnmapEmptyRegion) {
  makeRegion();

  ASSERT_EQ(map(PAGE_SIZE), mmap_base_ - PAGE_SIZE);
  EXPECT_EQ(memRegion_.unmapRegion(mmap_base_ - PAGE_SIZE * 3, PAGE_SIZE), 0);
  expectVmaList({{mmap_base_ - PAGE_SIZE, PAGE_SIZE}});
}

TEST_F(MemRegionTest, UnmapLength0) {
  makeRegion();

  // Should refuse a length 0 unmap
  ASSERT_EQ(map(PAGE_SIZE * 3), mmap_base_ - PAGE_SIZE * 3);
  EXPECT_EQ(memRegion_.unmapRegion(mmap_base_ - PAGE_SIZE, 0), -LINUX_EINVAL);
  ASSERT_EQ(ptRemovals_.size(), 0);
}

TEST_F(MemRegionTest, UnmapIntegerOverflow) {
  makeRegion();

  // Should refuse an unmap that overflows the address space
  ASSERT_EQ(map(PAGE_SIZE * 3), mmap_base_ - PAGE_SIZE * 3);
  EXPECT_EQ(
      memRegion_.unmapRegion(mmap_base_ - PAGE_SIZE, UINT64_MAX - PAGE_SIZE),
      -LINUX_EINVAL);
  ASSERT_EQ(ptRemovals_.size(), 0);
}

TEST_F(MemRegionTest, MmapFillsGapLeftByUnmap) {
  makeRegion();

  EXPECT_EQ(map(PAGE_SIZE), mmap_base_ - PAGE_SIZE);
  EXPECT_EQ(memRegion_.getVMASize(), 1);
  EXPECT_EQ(map(PAGE_SIZE * 2), mmap_base_ - PAGE_SIZE * 3);
  EXPECT_EQ(memRegion_.getVMASize(), 2);

  EXPECT_EQ(memRegion_.unmapRegion(mmap_base_ - PAGE_SIZE * 2, PAGE_SIZE),
            PAGE_SIZE);
  EXPECT_EQ(memRegion_.getVMASize(), 2);

  EXPECT_EQ(map(PAGE_SIZE), mmap_base_ - PAGE_SIZE * 2);
  expectVmaList({{mmap_base_ - PAGE_SIZE * 3, PAGE_SIZE},
                 {mmap_base_ - PAGE_SIZE * 2, PAGE_SIZE},
                 {mmap_base_ - PAGE_SIZE, PAGE_SIZE}});
}

TEST_F(MemRegionTest, MmapFillsGapLeftByUnmapWithHint) {
  makeRegion();

  EXPECT_EQ(map(PAGE_SIZE), mmap_base_ - PAGE_SIZE);
  EXPECT_EQ(memRegion_.getVMASize(), 1);
  EXPECT_EQ(map(PAGE_SIZE * 2), mmap_base_ - PAGE_SIZE * 3);
  EXPECT_EQ(memRegion_.getVMASize(), 2);

  EXPECT_EQ(memRegion_.unmapRegion(mmap_base_ - PAGE_SIZE * 2, PAGE_SIZE),
            PAGE_SIZE);
  EXPECT_EQ(memRegion_.getVMASize(), 2);

  EXPECT_EQ(map(PAGE_SIZE, mmap_base_ - PAGE_SIZE * 2),
            mmap_base_ - PAGE_SIZE * 2);
  expectVmaList({{mmap_base_ - PAGE_SIZE * 3, PAGE_SIZE},
                 {mmap_base_ - PAGE_SIZE * 2, PAGE_SIZE},
                 {mmap_base_ - PAGE_SIZE, PAGE_SIZE}});
}

}  // namespace
