#include "gtest/gtest.h"
#include "simeng/OS/Constants.hh"
#include "simeng/OS/PageTable.hh"

using namespace simeng::OS;

namespace {

TEST(PageTableTest, CreateMappingSmallerThanPageSize) {
  PageTable pTable = PageTable();

  pTable.createMapping(0, 0, 250);
  std::map<uint64_t, uint64_t> table = pTable.getTable();
  auto itr = table.find(0);

  ASSERT_EQ(table.size(), 1);
  ASSERT_NE(itr, table.end());
  ASSERT_EQ(itr->second, 0);
}

TEST(PageTableTest, CreateMappingEqualToPageSize) {
  PageTable pTable = PageTable();
  std::map<uint64_t, uint64_t> table;

  pTable.createMapping(0, 0, PAGE_SIZE);
  table = pTable.getTable();

  auto itr = table.find(0);
  ASSERT_EQ(table.size(), 1);
  ASSERT_NE(itr, table.end());
  ASSERT_EQ(itr->second, 0);
}

TEST(PageTableTest, CreateMappingGreaterThanPageSize) {
  PageTable pTable = PageTable();

  pTable.createMapping(0, 0, PAGE_SIZE * 3);
  std::map<uint64_t, uint64_t> table = pTable.getTable();

  ASSERT_EQ(table.size(), 3);

  auto itr = table.find(0);
  ASSERT_NE(itr, table.end());
  ASSERT_EQ(itr->second, 0);

  itr = table.find(PAGE_SIZE);
  ASSERT_NE(itr, table.end());
  ASSERT_EQ(itr->second, PAGE_SIZE);

  itr = table.find(PAGE_SIZE * 2);
  ASSERT_NE(itr, table.end());
  ASSERT_EQ(itr->second, PAGE_SIZE * 2);
}

TEST(PageTableTest, CreateMappingOverExistingMapping) {
  PageTable pTable = PageTable();

  // map [0, PAGE_SIZE * 3) -> [0, PAGE_SIZE * 3)
  pTable.createMapping(0, 0, PAGE_SIZE * 3);
  std::map<uint64_t, uint64_t> table = pTable.getTable();

  ASSERT_EQ(table.size(), 3);

  auto itr = table.find(0);
  ASSERT_NE(itr, table.end());
  ASSERT_EQ(itr->second, 0);

  itr = table.find(PAGE_SIZE);
  ASSERT_NE(itr, table.end());
  ASSERT_EQ(itr->second, PAGE_SIZE);

  itr = table.find(PAGE_SIZE * 2);
  ASSERT_NE(itr, table.end());
  ASSERT_EQ(itr->second, PAGE_SIZE * 2);

  // try to now map [PAGE_SIZE, PAGE_SIZE * 2) -> [PAGE_SIZE * 2, PAGE_SIZE * 3)
  uint64_t retVal = pTable.createMapping(PAGE_SIZE, PAGE_SIZE * 2, PAGE_SIZE);
  ASSERT_EQ(retVal,
            masks::faults::pagetable::FAULT | masks::faults::pagetable::MAP);
}

TEST(PageTableTest, TranslateVaddr) {
  PageTable pTable = PageTable();

  pTable.createMapping(0, PAGE_SIZE, PAGE_SIZE);
  std::map<uint64_t, uint64_t> table = pTable.getTable();

  ASSERT_EQ(table.size(), 1);
  uint64_t pAddrWOffset = pTable.translate(0);
  ASSERT_EQ(pAddrWOffset, PAGE_SIZE);

  pAddrWOffset = pTable.translate(10);
  ASSERT_EQ(pAddrWOffset, PAGE_SIZE + 10);

  // End addresses are not inclusive in a mapped range, therefore, in this test
  // case the address PAGE_SIZE is not mapped (0 to PAGE_SIZE - 1 is). Hence,
  // the translation should fail.
  pAddrWOffset = pTable.translate(PAGE_SIZE);
  ASSERT_EQ(pAddrWOffset, masks::faults::pagetable::FAULT |
                              masks::faults::pagetable::TRANSLATE);
}

TEST(PageTableTest, TranslateOnRangeLargerThanPage) {
  PageTable pTable = PageTable();

  // Map vaddr range [0, PAGE_SIZE * 3) -> paddr [PAGE_SIZE, PAGE_SIZE * 4)
  pTable.createMapping(0, PAGE_SIZE, PAGE_SIZE * 3);

  std::map<uint64_t, uint64_t> table = pTable.getTable();
  ASSERT_EQ(table.size(), 3);
  uint64_t pAddrWOffset = pTable.translate(0);
  ASSERT_EQ(pAddrWOffset, PAGE_SIZE);

  pAddrWOffset = pTable.translate(10);
  ASSERT_EQ(pAddrWOffset, PAGE_SIZE + 10);

  pAddrWOffset = pTable.translate(PAGE_SIZE + 1087);
  // Address PAGE_SIZE + 1087 would lie in a range greater than the first page
  // in the ptable i.e. [0, PAGE_SIZE). It must therefore lie on the second page
  // of [PAGE_SIZE, PAGE_SIZE * 2). With vaddr 0 mapping to paddr PAGE_SIZE, we
  // have that vaddr PAGE_SIZE + 1087 is mapped to PAGE_SIZE * 2 + 1087.

  ASSERT_EQ(pAddrWOffset, PAGE_SIZE * 2 + 1087);
}

TEST(PageTableTest, TranslateVaddrWithSameOffset) {
  PageTable pTable = PageTable();

  // Map range vaddr [0, PAGE_SIZE) -> paddr [PAGE_SIZE, PAGE_SIZE * 2)
  pTable.createMapping(0, PAGE_SIZE, PAGE_SIZE);

  // Map range vaddr [PAGE_SIZE, PAGE_SIZE * 3) -> paddr [PAGE_SIZE * 2,
  // PAGE_SIZE * 4)
  pTable.createMapping(PAGE_SIZE, PAGE_SIZE * 2, PAGE_SIZE * 2);
  std::map<uint64_t, uint64_t> table = pTable.getTable();

  ASSERT_EQ(table.size(), 3);
  uint64_t pAddrWOffset = pTable.translate(0);
  EXPECT_EQ(pAddrWOffset, PAGE_SIZE);

  pAddrWOffset = pTable.translate(PAGE_SIZE + 1);
  EXPECT_EQ(pAddrWOffset, PAGE_SIZE * 2 + 1);

  uint64_t mask = PAGE_SIZE - 1;
  uint64_t vaddr1 = PAGE_SIZE - 944;
  uint64_t vaddr2 = PAGE_SIZE * 2 - 944;

  ASSERT_EQ(vaddr1 & mask, vaddr2 & mask);

  uint64_t paddr1 = pTable.translate(vaddr1);
  uint64_t paddr2 = pTable.translate(vaddr2);
  EXPECT_EQ(paddr1, PAGE_SIZE * 2 - 944);
  EXPECT_EQ(paddr2, PAGE_SIZE * 3 - 944);

  EXPECT_EQ(paddr1 & mask, vaddr1 & mask);
  EXPECT_EQ(paddr2 & mask, vaddr2 & mask);
}

TEST(PageTableTest, DeleteMapping) {
  PageTable pTable = PageTable();

  pTable.createMapping(0, PAGE_SIZE, PAGE_SIZE);

  std::map<uint64_t, uint64_t> table = pTable.getTable();
  ASSERT_EQ(table.size(), 1);

  uint64_t pAddrWOffset = pTable.translate(0);
  EXPECT_EQ(pAddrWOffset, PAGE_SIZE);

  pAddrWOffset = pTable.translate(10);
  ASSERT_EQ(pAddrWOffset, PAGE_SIZE + 10);

  uint64_t retVal = pTable.deleteMapping(0, PAGE_SIZE);
  ASSERT_EQ(retVal, 0);

  table = pTable.getTable();
  ASSERT_EQ(table.size(), 0);

  pAddrWOffset = pTable.translate(0);
  ASSERT_EQ(pAddrWOffset, masks::faults::pagetable::FAULT |
                              masks::faults::pagetable::TRANSLATE);
}

TEST(PageTableTest, DeleteMappingGreaterThanExistingMapping) {
  PageTable pTable = PageTable();

  // Map vaddr range [0, PAGE_SIZE * 3) -> paddr [PAGE_SIZE, PAGE_SIZE * 4)
  pTable.createMapping(0, PAGE_SIZE, PAGE_SIZE * 3);

  std::map<uint64_t, uint64_t> table = pTable.getTable();
  ASSERT_EQ(table.size(), 3);

  uint64_t pAddrWOffset = pTable.translate(0);
  ASSERT_EQ(pAddrWOffset, PAGE_SIZE);

  pAddrWOffset = pTable.translate(45);
  ASSERT_EQ(pAddrWOffset, PAGE_SIZE + 45);

  // Try to delete a mapping greater than size of mapping.
  uint64_t retVal = pTable.deleteMapping(0, PAGE_SIZE * 4);
  ASSERT_EQ(retVal, 0);

  table = pTable.getTable();
  ASSERT_EQ(table.size(), 0);
}

TEST(PageTableTest, DeleteMappingAtUnalignedAddr) {
  PageTable pTable = PageTable();

  // Map vaddr range [0, PAGE_SIZE) -> paddr [PAGE_SIZE, PAGE_SIZE * 2)
  pTable.createMapping(0, PAGE_SIZE, PAGE_SIZE);

  std::map<uint64_t, uint64_t> table = pTable.getTable();
  ASSERT_EQ(table.size(), 1);

  uint64_t pAddrWOffset = pTable.translate(0);
  ASSERT_EQ(pAddrWOffset, PAGE_SIZE);

  pAddrWOffset = pTable.translate(45);
  ASSERT_EQ(pAddrWOffset, PAGE_SIZE + 45);

  // This will delete the page assosciate in which the addr resides.
  uint64_t retVal = pTable.deleteMapping(PAGE_SIZE - 42, PAGE_SIZE);
  ASSERT_EQ(retVal, 0);

  pAddrWOffset = pTable.translate(0);
  ASSERT_EQ(pAddrWOffset, masks::faults::pagetable::FAULT |
                              masks::faults::pagetable::TRANSLATE);

  table = pTable.getTable();
  ASSERT_EQ(table.size(), 0);
}

TEST(PageTableTest, DeleteMappingAtUnalignedSizes) {
  PageTable pTable = PageTable();

  // Map vaddr range [0, PAGE_SIZE * 2) -> paddr [PAGE_SIZE, PAGE_SIZE * 3)
  pTable.createMapping(0, PAGE_SIZE, PAGE_SIZE * 2);

  std::map<uint64_t, uint64_t> table = pTable.getTable();
  ASSERT_EQ(table.size(), 2);

  uint64_t pAddrWOffset = pTable.translate(0);
  ASSERT_EQ(pAddrWOffset, PAGE_SIZE);

  // This should delete the first mapping i.e [0, PAGE_SIZE) -> [PAGE_SIZE,
  // PAGE_SIZE * 2)
  uint64_t retVal = pTable.deleteMapping(42, PAGE_SIZE - 84);
  ASSERT_EQ(retVal, 0);

  pAddrWOffset = pTable.translate(0);
  ASSERT_EQ(pAddrWOffset, masks::faults::pagetable::FAULT |
                              masks::faults::pagetable::TRANSLATE);

  table = pTable.getTable();
  ASSERT_EQ(table.size(), 1);
}

TEST(PageTableTest, DeleteMappingInBetweenTwoPages) {
  PageTable pTable = PageTable();

  // Map vaddr range [0, PAGE_SIZE * 3) -> paddr [PAGE_SIZE, PAGE_SIZE * 4)
  pTable.createMapping(0, PAGE_SIZE, PAGE_SIZE * 3);

  std::map<uint64_t, uint64_t> table = pTable.getTable();
  ASSERT_EQ(table.size(), 3);

  uint64_t pAddrWOffset = pTable.translate(0);
  ASSERT_EQ(pAddrWOffset, PAGE_SIZE);

  pAddrWOffset = pTable.translate(PAGE_SIZE + 2);
  ASSERT_EQ(pAddrWOffset, PAGE_SIZE * 2 + 2);

  pAddrWOffset = pTable.translate(PAGE_SIZE * 2 + 193);
  ASSERT_EQ(pAddrWOffset, PAGE_SIZE * 3 + 193);

  // Delete the middle page, i.e [PAGE_SIZE, PAGE_SIZE * 2) -> [PAGE_SIZE * 2,
  // PAGE_SIZE * 3)
  uint64_t retVal = pTable.deleteMapping(PAGE_SIZE, PAGE_SIZE);
  ASSERT_EQ(retVal, 0);

  pAddrWOffset = pTable.translate(PAGE_SIZE + 2);
  ASSERT_EQ(pAddrWOffset, masks::faults::pagetable::FAULT |
                              masks::faults::pagetable::TRANSLATE);

  table = pTable.getTable();
  ASSERT_EQ(table.size(), 2);
}

TEST(PageTableTest, DeleteNonExistentMapping) {
  PageTable pTable = PageTable();

  // Map vaddr range [0, PAGE_SIZE) -> paddr [PAGE_SIZE, PAGE_SIZE * 2)
  pTable.createMapping(0, PAGE_SIZE, PAGE_SIZE);

  std::map<uint64_t, uint64_t> table = pTable.getTable();
  ASSERT_EQ(table.size(), 1);

  uint64_t pAddrWOffset = pTable.translate(0);
  ASSERT_EQ(pAddrWOffset, PAGE_SIZE);

  pAddrWOffset = pTable.translate(PAGE_SIZE + 2);
  ASSERT_EQ(pAddrWOffset, masks::faults::pagetable::FAULT |
                              masks::faults::pagetable::TRANSLATE);

  // This should attempt to delete non-existent mapping [PAGE_SIZE, PAGE_SIZE *
  // 2)
  uint64_t retVal = pTable.deleteMapping(PAGE_SIZE, PAGE_SIZE);
  ASSERT_EQ(retVal, 0);

  table = pTable.getTable();
  ASSERT_EQ(table.size(), 1);
}

}  // namespace
