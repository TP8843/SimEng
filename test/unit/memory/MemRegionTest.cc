#include "gtest/gtest.h"
#include "simeng/OS/Constants.hh"
#include "simeng/OS/MemRegion.hh"
#include "simeng/OS/Vma.hh"

using namespace simeng::OS;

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

    void makeRegion(uint64_t heapReservedEnd = 0) {
      memRegion_ = MemRegion {
        mmap_end_, // initial brk / heap start
        mmap_base_, // mmap base
        mmap_end_, // mmap end
        mmap_base_, // stack guard address
        stack_top_, // process image size
        [](uint64_t vaddr, size_t size) -> uint64_t { return 0; },
        heapReservedEnd,
      };

      baseVmaCount_ = memRegion_.getVMASize();
    }

    uint64_t stack_top_;
    uint64_t stack_size_;
    uint64_t stack_end_;
    uint64_t stack_guard_gap_;
    uint64_t mmap_base_;
    uint64_t mmap_end_;

    // Number of VMA entries at start of test
    size_t baseVmaCount_;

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
    ASSERT_EQ(memRegion_.getVMASize(), baseVmaCount_);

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
    ASSERT_EQ(memRegion_.getVMASize(), baseVmaCount_ + 1);

    VMA vma = memRegion_.getVMAFromAddr(PAGE_SIZE);
    EXPECT_EQ(vma.vmStart_, PAGE_SIZE);
    EXPECT_EQ(vma.vmSize_, PAGE_SIZE);
  }

  TEST_F(MemRegionTest, BrkGrowWithinPageUsesPreviousVMA) {
    makeRegion();
    ASSERT_EQ(memRegion_.getBrk(), PAGE_SIZE);
    ASSERT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE + 1), PAGE_SIZE + 1);
    ASSERT_EQ(memRegion_.getBrk(), PAGE_SIZE + 1);
    ASSERT_EQ(memRegion_.getVMASize(), baseVmaCount_ + 1);

    VMA vma = memRegion_.getVMAFromAddr(PAGE_SIZE);
    EXPECT_EQ(vma.vmStart_, PAGE_SIZE);
    EXPECT_EQ(vma.vmSize_, PAGE_SIZE);

    // Update brk within page, should use previous VMA
    ASSERT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE * 2 - 42), PAGE_SIZE * 2 - 42);
    EXPECT_EQ(memRegion_.getVMASize(), baseVmaCount_ + 1);

    vma = memRegion_.getVMAFromAddr(PAGE_SIZE);
    EXPECT_EQ(vma.vmStart_, PAGE_SIZE);
    EXPECT_EQ(vma.vmSize_, PAGE_SIZE);
  }

  TEST_F(MemRegionTest, BrkShrinkReleasesPages) {
    makeRegion();
    ASSERT_EQ(memRegion_.getBrk(), PAGE_SIZE);
    
    // Update brk to new value
    ASSERT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE * 2), PAGE_SIZE * 2);
    ASSERT_EQ(memRegion_.getVMASize(), baseVmaCount_ + 1);

    VMA vma = memRegion_.getVMAFromAddr(PAGE_SIZE);
    EXPECT_EQ(vma.vmStart_, PAGE_SIZE);
    EXPECT_EQ(vma.vmSize_, PAGE_SIZE);

    // Shrink brk, pages should be released
    ASSERT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE), PAGE_SIZE);
    ASSERT_EQ(memRegion_.getVMASize(), baseVmaCount_);

    vma = memRegion_.getVMAFromAddr(PAGE_SIZE);
    EXPECT_EQ(vma.vmStart_, 0);
    EXPECT_EQ(vma.vmSize_, 0);
  }

  TEST_F(MemRegionTest, BrkShrinkThenRegrow) {
    makeRegion();
    ASSERT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE), PAGE_SIZE);
    ASSERT_EQ(memRegion_.getVMASize(), baseVmaCount_);

    // Grow brk
    ASSERT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE * 2), PAGE_SIZE * 2);
    ASSERT_EQ(memRegion_.getVMASize(), baseVmaCount_ + 1);

    VMA vma = memRegion_.getVMAFromAddr(PAGE_SIZE);
    EXPECT_EQ(vma.vmStart_, PAGE_SIZE);
    EXPECT_EQ(vma.vmSize_, PAGE_SIZE);

    // Shrink brk
    ASSERT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE), PAGE_SIZE);
    ASSERT_EQ(memRegion_.getVMASize(), baseVmaCount_);

    vma = memRegion_.getVMAFromAddr(PAGE_SIZE);
    EXPECT_EQ(vma.vmStart_, 0);
    EXPECT_EQ(vma.vmSize_, 0);

    // Regrow brk, pages should be reacquired without failure
    ASSERT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE * 2), PAGE_SIZE * 2);
    ASSERT_EQ(memRegion_.getVMASize(), baseVmaCount_ + 1);

    vma = memRegion_.getVMAFromAddr(PAGE_SIZE);
    EXPECT_EQ(vma.vmStart_, PAGE_SIZE);
    EXPECT_EQ(vma.vmSize_, PAGE_SIZE);
  }

  TEST_F(MemRegionTest, BrkStopsAtMmapVma) {
    makeRegion();
    // Create mmap region
    memRegion_.mmapRegion(PAGE_SIZE * 3, PAGE_SIZE, PROT_READ, syscalls::mmap::flags::SIMENG_MAP_FIXED, HostFileMMap());
    ASSERT_EQ(memRegion_.getVMASize(), baseVmaCount_ + 1);

    // Grow brk, should allow update up to mmap region
    ASSERT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE * 2), PAGE_SIZE * 2);
    ASSERT_EQ(memRegion_.getVMASize(), baseVmaCount_ + 2);

    // Test boundary conditions
    ASSERT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE * 3), PAGE_SIZE * 3);
    ASSERT_EQ(memRegion_.getVMASize(), baseVmaCount_ + 3);
    
    // Should not allow growth through mmap region
    ASSERT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE * 4), PAGE_SIZE * 3);
    ASSERT_EQ(memRegion_.getVMASize(), baseVmaCount_ + 3);
  }

  TEST_F(MemRegionTest, BrkGrowPastMmapBase) {
    makeRegion();
    
    // Can grow right up to mmap base
    ASSERT_EQ(memRegion_.updateBrkRegion(mmap_base_), mmap_base_);
    ASSERT_EQ(memRegion_.getVMASize(), baseVmaCount_ + 1);

    testing::internal::CaptureStderr();

    // Growth beyond mmap base is refused: current brk is returned
    ASSERT_EQ(memRegion_.updateBrkRegion(mmap_base_ + PAGE_SIZE), mmap_base_);
    ASSERT_EQ(memRegion_.getVMASize(), baseVmaCount_ + 1);

    // Should print warning to stderr
    std::string str = testing::internal::GetCapturedStderr();
    EXPECT_EQ(str, 
      "[SimEng:MemRegion] Attempting to increase program break "
      "beyond stack guard gap.\n");
  }

  TEST_F(MemRegionTest, BrkWithinReservedHeap) {
    makeRegion(PAGE_SIZE * 3);
    ASSERT_EQ(memRegion_.getBrk(), PAGE_SIZE);
    ASSERT_EQ(memRegion_.getVMASize(), baseVmaCount_);
    
    // Can grow within reserved heap with no new VMA
    ASSERT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE * 2), PAGE_SIZE * 2);
    EXPECT_EQ(memRegion_.getVMASize(), baseVmaCount_);

    // Only creates a new VMA when exceeding reserved heap size
    EXPECT_EQ(memRegion_.updateBrkRegion(PAGE_SIZE * 4), PAGE_SIZE * 4);
    EXPECT_EQ(memRegion_.getVMASize(), baseVmaCount_ + 1);

    VMA vma = memRegion_.getVMAFromAddr(PAGE_SIZE * 3);
    EXPECT_EQ(vma.vmStart_, PAGE_SIZE * 3);
    EXPECT_EQ(vma.vmSize_, PAGE_SIZE);
    
  }

} // namespace