#include "RISCVRegressionTest.hh"

namespace {

using InstStore = RISCVRegressionTest;
using namespace simeng::arch::riscv::InstructionGroups;

TEST_P(InstStore, sb) {
  initialHeapData_.resize(16);
  uint32_t* heap = reinterpret_cast<uint32_t*>(initialHeapData_.data());
  heap[0] = 0x12345678;

  RUN_RISCV(R"(
      # Get heap address
      li a7, 214
      ecall

      addi t6, t6, 0xAA
      sb t6, 2(a0)
      addi t6, t6, 0xAA  # 0xAA + 0xAA = 0x154
      sb t6, 6(a0)
  )");

  const uint64_t heapStart = process_->getHeapStart();
  EXPECT_EQ(getGeneralRegister<uint64_t>(10), heapStart);
  EXPECT_EQ(getMemoryValue<uint32_t>(heapStart + 1), 0x0012AA56);
  EXPECT_EQ(getMemoryValue<uint32_t>(heapStart + 5), 0x00005400);

  EXPECT_GROUP(R"(sb t6, 6(a0))", STORE_INT);
}

TEST_P(InstStore, sh) {
  initialHeapData_.resize(16);
  uint32_t* heap = reinterpret_cast<uint32_t*>(initialHeapData_.data());
  heap[0] = 0x12345678;

  RUN_RISCV(R"(
      # Get heap address
      li a7, 214
      ecall

      li t6, 0xAA
      sh t6, 1(a0)
      addi t6, t6, 0xAA  # 0xAA + 0xAA = 154
      sh t6, 6(a0)

      slli t6, t6, 8
      addi t6, t6, 0xAA  # 154AA
      sh t6, 10(a0)
  )");

  const uint64_t heapStart = process_->getHeapStart();
  EXPECT_EQ(getGeneralRegister<uint64_t>(10), heapStart);
  EXPECT_EQ(getMemoryValue<uint32_t>(heapStart), 0x1200AA78);
  EXPECT_EQ(getMemoryValue<uint32_t>(heapStart + 5), 0x00015400);
  EXPECT_EQ(getMemoryValue<uint32_t>(heapStart + 9), 0x0054AA00);

  EXPECT_GROUP(R"(sh t6, 10(a0))", STORE_INT);
}

TEST_P(InstStore, sw) {
  initialHeapData_.resize(16);
  uint32_t* heap = reinterpret_cast<uint32_t*>(initialHeapData_.data());
  heap[0] = 0x12345678;
  heap[1] = 0xDEADBEEF;
  heap[2] = 0x87654321;

  RUN_RISCV(R"(
      # Get heap address
      li a7, 214
      ecall

      li t6, 0xAA
      sw t6, 1(a0)

      addi t6, t6, 0xAA  # 0xAA + 0xAA = 154
      slli t6, t6, 16
      addi t6, t6, 0xAA  # 0x15400AA
      sw t6, 7(a0)

      slli t6, t6, 8
      sw t6, 0(sp)
  )");

  const uint64_t heapStart = process_->getHeapStart();
  EXPECT_EQ(getGeneralRegister<uint64_t>(10), heapStart);
  EXPECT_EQ(getMemoryValue<uint64_t>(heapStart), 0xAAADBE000000AA78);
  EXPECT_EQ(getMemoryValue<uint64_t>(heapStart + 5), 0x0087015400AAADBE);
  EXPECT_EQ(getMemoryValue<uint32_t>(process_->getStackPointer()),
            0x5400AA00);

  EXPECT_GROUP(R"(sw t6, 0(sp))", STORE_INT);
}

TEST_P(InstStore, sd) {
  initialHeapData_.resize(16);
  uint32_t* heap = reinterpret_cast<uint32_t*>(initialHeapData_.data());
  heap[0] = 0x12345678;
  heap[1] = 0xDEADBEEF;
  heap[2] = 0x87654321;

  RUN_RISCV(R"(
      # Get heap address
      li a7, 214
      ecall

      addi t6, t6, 0xAA
      addi t6, t6, 0xAA
      slli t6, t6, 32
      addi t6, t6, 0xAA  # 0x00000154000000AA
      addi a0, a0, 4
      sd t6, -2(a0)

      slli t6, t6, 8 # 0x000154000000AA01
      addi t6, t6, 1
      sd t6, 4(sp)
  )");

  const uint64_t heapStart = process_->getHeapStart();
  EXPECT_EQ(getGeneralRegister<uint64_t>(10), heapStart + 4);
  EXPECT_EQ(getMemoryValue<uint64_t>(heapStart), 0x0154000000AA5678);
  EXPECT_EQ(getMemoryValue<uint64_t>(heapStart + 4), 0x8765000001540000);
  EXPECT_EQ(getMemoryValue<uint64_t>(process_->getStackPointer() + 4),
            0x000154000000AA01);

  EXPECT_GROUP(R"(sd t6, 4(sp))", STORE_INT);
}

INSTANTIATE_TEST_SUITE_P(RISCV, InstStore,
                         ::testing::Values(std::make_tuple(EMULATION, "{}")),
                         paramToString);

}  // namespace
