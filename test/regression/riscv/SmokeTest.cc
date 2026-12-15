#include "RISCVRegressionTest.hh"

namespace {

using SmokeTest = RISCVRegressionTest;
using namespace simeng::arch::riscv::InstructionGroups;

// Test that a trivial instruction will execute
TEST_P(SmokeTest, instruction) {
  RUN_RISCV(R"(
    addi a5,a5,32
  )");
  EXPECT_EQ(getGeneralRegister<uint64_t>(15), 32u);
  EXPECT_GROUP(R"(addi a5,a5,32)", INT_SIMPLE_ARTH);
}

INSTANTIATE_TEST_SUITE_P(
    RISCV, SmokeTest,
    ::testing::Values(std::make_tuple(EMULATION, "{}"),
                      std::make_tuple(INORDER, "{}"),
                      std::make_tuple(OUTOFORDER,
                                      "{Memory-Hierarchy: "
                                      "{DRAM: "
                                      "{Interface-Type: Fixed, Access-Latency: 4}}}")),
    paramToString);

// Test that a store over an instruction that has already been fetched and
// executed takes effect when the instruction runs again (self-modifying
// code): the first pass runs `addi a0, zero, 1`, then overwrites it with
// `addi a0, zero, 42` and loops back. Raw words keep both 4 bytes long.
TEST_P(SmokeTest, selfModifyingCode) {
  RUN_RISCV(R"(
    li t3, 0
    li t4, 2
    la t1, patched
    li t2, 0x02A00513
  patched:
    .word 0x00100513
    addi t3, t3, 1
    beq t3, t4, done
    sw t2, 0(t1)
    j patched
  done:
  )");
  EXPECT_EQ(getGeneralRegister<uint64_t>(28), 2u);
  EXPECT_EQ(getGeneralRegister<uint64_t>(10), 42u);
}
}  // namespace
