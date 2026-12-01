#include <cfenv>

#include "../ConfigInit.hh"
#include "../MockCore.hh"
#include "arch/riscv/InstructionMetadata.hh"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "simeng/ArchitecturalRegisterFileSet.hh"
#include "simeng/arch/riscv/Architecture.hh"
#include "simeng/arch/riscv/ExceptionHandler.hh"
#include "simeng/arch/riscv/Instruction.hh"

namespace simeng {
namespace arch {
namespace riscv {

using ::testing::_;
using ::testing::AnyNumber;
using ::testing::HasSubstr;
using ::testing::Not;
using ::testing::Return;
using ::testing::ReturnRef;

class RiscVExceptionHandlerTest : public ::testing::Test {
 public:
  RiscVExceptionHandlerTest()
      : arch(),
        physRegFileSet(config::SimInfo::getArchRegStruct()),
        archRegFileSet(physRegFileSet),
        core() {}

 protected:
  ConfigInit configInit = ConfigInit(config::ISA::RV64, "");

  Architecture arch;

  RegisterFileSet physRegFileSet;
  ArchitecturalRegisterFileSet archRegFileSet;

  MockCore core;

  // addi sp, ra, 2000 --- Just need a valid instruction to hijack
  const std::array<uint8_t, 4> validInstrBytes = {0x13, 0x81, 0x00, 0x7d};

  /** Helper constants for RISC-V general-purpose registers. Syscall arguments
   * are passed in a0-a5 (x10-x15), the syscall number in a7 (x17), and the
   * return value in a0. */
  static constexpr Register A0 = {RegisterType::GENERAL, 10};
  static constexpr Register A1 = {RegisterType::GENERAL, 11};
  static constexpr Register A2 = {RegisterType::GENERAL, 12};
  static constexpr Register A3 = {RegisterType::GENERAL, 13};
  static constexpr Register A4 = {RegisterType::GENERAL, 14};
  static constexpr Register A5 = {RegisterType::GENERAL, 15};
  static constexpr Register A7 = {RegisterType::GENERAL, 17};

  /** Core ID and thread ID reported by the mocked core. */
  static constexpr uint16_t coreId = 3;
  static constexpr uint64_t tid = 42;

  /** Create an instruction which raises the given `exception`, located at
   * `insnAddr`. For a SupervisorCall, the syscall itself is defined by the
   * values in `archRegFileSet` (a7 = syscall number, a0-a5 = arguments). */
  std::shared_ptr<Instruction> createExceptionInsn(
      uint64_t insnAddr,
      InstructionException exception = InstructionException::SupervisorCall) {
    MacroOp uops;
    arch.predecode(validInstrBytes.data(), validInstrBytes.size(), insnAddr,
                   uops);
    auto insn = std::make_shared<Instruction>(
        arch, static_cast<Instruction*>(uops[0].get())->getMetadata(),
        exception);
    insn->setInstructionAddress(insnAddr);
    return insn;
  }

  /** Configure the mocked core getters used whilst handling an exception.
   * They may be called any number of times (e.g. printException() queries the
   * thread ID), so don't constrain the call counts. */
  void setUpCoreMocks() {
    ON_CALL(core, getArchitecturalRegisterFileSet())
        .WillByDefault(ReturnRef(archRegFileSet));
    ON_CALL(core, getCoreId()).WillByDefault(Return(coreId));
    ON_CALL(core, getCurrentTID()).WillByDefault(Return(tid));
    EXPECT_CALL(core, getArchitecturalRegisterFileSet()).Times(AnyNumber());
    EXPECT_CALL(core, getCoreId()).Times(AnyNumber());
    EXPECT_CALL(core, getCurrentTID()).Times(AnyNumber());
  }
};

// All system calls are tested end-to-end in /test/regression/riscv/Syscall.cc

// Test that uname, which is handled within the exception handler rather than
// by SimOS, is processed successfully
TEST_F(RiscVExceptionHandlerTest, testSyscall_uname) {
  const uint64_t insnAddr = 0x4;
  std::shared_ptr<Instruction> insn = createExceptionInsn(insnAddr);

  // uname(buf = 1234)
  archRegFileSet.set(A7, RegisterValue(160, 8));
  archRegFileSet.set(A0, RegisterValue(1234, 8));
  setUpCoreMocks();

  // Handled locally, so never sent to SimOS
  EXPECT_CALL(core, sendSyscall(_)).Times(0);

  ExceptionHandler handler(core);
  handler.registerException(insn);
  EXPECT_TRUE(handler.tick());

  const ExceptionResult& result = handler.getResult();
  EXPECT_FALSE(result.fatal);
  EXPECT_FALSE(result.idleAfterSyscall);
  EXPECT_EQ(result.instructionAddress, insnAddr + 4);
  EXPECT_EQ(result.stateChange.type, OS::ChangeType::REPLACEMENT);
  EXPECT_EQ(result.stateChange.modifiedRegisters, std::vector<Register>{A0});
  std::vector<RegisterValue> modRegVals = {{0ull, 8}};
  EXPECT_EQ(result.stateChange.modifiedRegisterValues, modRegVals);
  // Each utsname field is 65 bytes long. RISC-V also fills in domainname
  std::vector<memory::MemoryAccessTarget> modMemTargets = {
      {1234, 6},
      {1234 + 65, 13},
      {1234 + (65 * 2), 42},
      {1234 + (65 * 3), 35},
      {1234 + (65 * 4), 8},
      {1234 + (65 * 5), 7}};
  EXPECT_EQ(result.stateChange.memoryAddresses, modMemTargets);
  std::vector<RegisterValue> modMemVals = {
      RegisterValue("Linux"),
      RegisterValue("fedora-riscv"),
      RegisterValue("5.5.0-0.rc5.git0.1.1.riscv64.fc32.riscv64"),
      RegisterValue("#1 SMP Mon Jan 6 17:31:22 UTC 2020"),
      RegisterValue("riscv64"),
      RegisterValue("(none)")};
  EXPECT_EQ(result.stateChange.memoryAddressValues, modMemVals);
}

// Test that a syscall handled by SimOS is forwarded, waited on, and completed
TEST_F(RiscVExceptionHandlerTest, forwardedSyscall_write) {
  const uint64_t insnAddr = 0x4;
  std::shared_ptr<Instruction> insn = createExceptionInsn(insnAddr);

  // write(fd = 1, buf = 0x1000, count = 13)
  archRegFileSet.set(A7, RegisterValue(64, 8));
  archRegFileSet.set(A0, RegisterValue(1, 8));
  archRegFileSet.set(A1, RegisterValue(0x1000, 8));
  archRegFileSet.set(A2, RegisterValue(13, 8));
  setUpCoreMocks();

  std::vector<OS::SyscallInfo> sent;
  EXPECT_CALL(core, sendSyscall(_))
      .WillOnce([&sent](OS::SyscallInfo info) { sent.push_back(info); });

  ExceptionHandler handler(core);
  handler.registerException(insn);

  // First tick forwards the syscall and waits for SimOS
  EXPECT_FALSE(handler.tick());
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].syscallId, 64u);
  EXPECT_EQ(sent[0].coreId, coreId);
  EXPECT_EQ(sent[0].threadId, tid);
  EXPECT_EQ(sent[0].registerArguments[0], RegisterValue(1, 8));
  EXPECT_EQ(sent[0].registerArguments[1], RegisterValue(0x1000, 8));
  EXPECT_EQ(sent[0].registerArguments[2], RegisterValue(13, 8));
  // The result is returned in a0
  EXPECT_EQ(sent[0].ret, A0);

  // No result yet: keeps waiting, and doesn't resend
  EXPECT_FALSE(handler.tick());

  // SimOS replies: 13 bytes written
  handler.processSyscallResult(
      {false, false, 64, coreId,
       {OS::ChangeType::REPLACEMENT, {A0}, {RegisterValue(13, 8)}}});
  EXPECT_TRUE(handler.tick());

  const ExceptionResult& result = handler.getResult();
  EXPECT_FALSE(result.fatal);
  EXPECT_FALSE(result.idleAfterSyscall);
  EXPECT_EQ(result.instructionAddress, insnAddr + 4);
  EXPECT_EQ(result.stateChange.modifiedRegisters, std::vector<Register>{A0});
  EXPECT_EQ(result.stateChange.modifiedRegisterValues,
            std::vector<RegisterValue>{RegisterValue(13, 8)});
}

// Test that a forwarded syscall whose result asks for the core to go idle
// (e.g. a futex wait) passes that request through in the exception result
TEST_F(RiscVExceptionHandlerTest, forwardedSyscall_idleAfterSyscall) {
  const uint64_t insnAddr = 0x4;
  std::shared_ptr<Instruction> insn = createExceptionInsn(insnAddr);

  // futex(uaddr = 0x2000, op = 128 /* FUTEX_WAIT_PRIVATE */, val = 0)
  archRegFileSet.set(A7, RegisterValue(98, 8));
  archRegFileSet.set(A0, RegisterValue(0x2000, 8));
  archRegFileSet.set(A1, RegisterValue(128, 8));
  archRegFileSet.set(A2, RegisterValue(0, 8));
  setUpCoreMocks();

  std::vector<OS::SyscallInfo> sent;
  EXPECT_CALL(core, sendSyscall(_))
      .WillOnce([&sent](OS::SyscallInfo info) { sent.push_back(info); });

  ExceptionHandler handler(core);
  handler.registerException(insn);

  EXPECT_FALSE(handler.tick());
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].syscallId, 98u);

  // SimOS replies that the core should go idle once the syscall completes
  handler.processSyscallResult(
      {false, true, 98, coreId,
       {OS::ChangeType::REPLACEMENT, {A0}, {RegisterValue(0, 8)}}});
  EXPECT_TRUE(handler.tick());

  const ExceptionResult& result = handler.getResult();
  EXPECT_FALSE(result.fatal);
  EXPECT_TRUE(result.idleAfterSyscall);
  EXPECT_EQ(result.instructionAddress, insnAddr + 4);
  EXPECT_EQ(result.stateChange.modifiedRegisters, std::vector<Register>{A0});
  EXPECT_EQ(result.stateChange.modifiedRegisterValues,
            std::vector<RegisterValue>{RegisterValue(0, 8)});
}

// Test that a fatal result for futex with an unsupported operation is fatal and
// reports the unsupported arguments
TEST_F(RiscVExceptionHandlerTest, forwardedSyscall_fatalUnsupportedFutexOp) {
  const uint64_t insnAddr = 0x4;
  std::shared_ptr<Instruction> insn = createExceptionInsn(insnAddr);

  // futex(uaddr = 0x2000, op = 0 /* FUTEX_WAIT */)
  // Only op 129 (FUTEX_WAKE_PRIVATE) is supported
  archRegFileSet.set(A7, RegisterValue(98, 8));
  archRegFileSet.set(A0, RegisterValue(0x2000, 8));
  archRegFileSet.set(A1, RegisterValue(0, 8));
  setUpCoreMocks();

  EXPECT_CALL(core, sendSyscall(_)).Times(1);

  ExceptionHandler handler(core);
  handler.registerException(insn);
  EXPECT_FALSE(handler.tick());

  // SimOS reports the syscall as fatal
  handler.processSyscallResult({true, false, 98, coreId, {}});

  testing::internal::CaptureStdout();
  EXPECT_TRUE(handler.tick());
  std::string out = testing::internal::GetCapturedStdout();

  EXPECT_TRUE(handler.getResult().fatal);
  EXPECT_THAT(out, HasSubstr("Unsupported arguments for syscall: 98"));
}

// Test that a fatal futex result with the supported operation is still fatal,
// but isn't reported as having unsupported arguments
TEST_F(RiscVExceptionHandlerTest, forwardedSyscall_fatalSupportedFutexOp) {
  const uint64_t insnAddr = 0x4;
  std::shared_ptr<Instruction> insn = createExceptionInsn(insnAddr);

  // futex(uaddr = 0x2000, op = 129 /* FUTEX_WAKE_PRIVATE */)
  archRegFileSet.set(A7, RegisterValue(98, 8));
  archRegFileSet.set(A0, RegisterValue(0x2000, 8));
  archRegFileSet.set(A1, RegisterValue(129, 8));
  setUpCoreMocks();

  EXPECT_CALL(core, sendSyscall(_)).Times(1);

  ExceptionHandler handler(core);
  handler.registerException(insn);
  EXPECT_FALSE(handler.tick());

  handler.processSyscallResult({true, false, 98, coreId, {}});

  testing::internal::CaptureStdout();
  EXPECT_TRUE(handler.tick());
  std::string out = testing::internal::GetCapturedStdout();

  EXPECT_TRUE(handler.getResult().fatal);
  EXPECT_THAT(out, Not(HasSubstr("Unsupported arguments")));
}

// Test that mbind is forwarded to SimOS, and that all six argument 
// registers are passed on
TEST_F(RiscVExceptionHandlerTest, forwardedSyscall_mbindAllArguments) {
  const uint64_t insnAddr = 0x4;
  std::shared_ptr<Instruction> insn = createExceptionInsn(insnAddr);

  // mbind(addr, len, mode, nodemask, maxnode, flags)
  archRegFileSet.set(A7, RegisterValue(235, 8));
  archRegFileSet.set(A0, RegisterValue(0x10000, 8));
  archRegFileSet.set(A1, RegisterValue(0x4000, 8));
  archRegFileSet.set(A2, RegisterValue(1, 8));
  archRegFileSet.set(A3, RegisterValue(0x3000, 8));
  archRegFileSet.set(A4, RegisterValue(64, 8));
  archRegFileSet.set(A5, RegisterValue(2, 8));
  setUpCoreMocks();

  std::vector<OS::SyscallInfo> sent;
  EXPECT_CALL(core, sendSyscall(_))
      .WillOnce([&sent](OS::SyscallInfo info) { sent.push_back(info); });

  ExceptionHandler handler(core);
  handler.registerException(insn);
  EXPECT_FALSE(handler.tick());

  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].syscallId, 235u);
  EXPECT_EQ(sent[0].coreId, coreId);
  EXPECT_EQ(sent[0].threadId, tid);
  EXPECT_EQ(sent[0].registerArguments[0], RegisterValue(0x10000, 8));
  EXPECT_EQ(sent[0].registerArguments[1], RegisterValue(0x4000, 8));
  EXPECT_EQ(sent[0].registerArguments[2], RegisterValue(1, 8));
  EXPECT_EQ(sent[0].registerArguments[3], RegisterValue(0x3000, 8));
  EXPECT_EQ(sent[0].registerArguments[4], RegisterValue(64, 8));
  EXPECT_EQ(sent[0].registerArguments[5], RegisterValue(2, 8));
  EXPECT_EQ(sent[0].ret, A0);

  // Complete the syscall
  handler.processSyscallResult(
      {false, false, 235, coreId,
       {OS::ChangeType::REPLACEMENT, {A0}, {RegisterValue(0, 8)}}});
  EXPECT_TRUE(handler.tick());
  EXPECT_FALSE(handler.getResult().fatal);
  EXPECT_EQ(handler.getResult().instructionAddress, insnAddr + 4);
}

// Test that an unrecognised syscall is not forwarded to SimOS, and is fatal
TEST_F(RiscVExceptionHandlerTest, unrecognisedSyscall) {
  const uint64_t insnAddr = 0x4;
  std::shared_ptr<Instruction> insn = createExceptionInsn(insnAddr);

  // Syscall number with no handling in SimEng
  archRegFileSet.set(A7, RegisterValue(999, 8));
  setUpCoreMocks();

  EXPECT_CALL(core, sendSyscall(_)).Times(0);

  ExceptionHandler handler(core);
  handler.registerException(insn);

  testing::internal::CaptureStdout();
  EXPECT_TRUE(handler.tick());
  std::string out = testing::internal::GetCapturedStdout();

  EXPECT_TRUE(handler.getResult().fatal);
  EXPECT_THAT(out, HasSubstr("Unrecognised syscall: 999"));
}

// Test that a CSRRW to the frm (floating-point rounding mode) CSR, which raises
// a PipelineFlush exception, updates the host rounding mode and writes the
// shifted rounding mode to the destination register
TEST_F(RiscVExceptionHandlerTest, pipelineFlush_csrrwFrm) {
  setUpCoreMocks();
  EXPECT_CALL(core, sendSyscall(_)).Times(0);

  // csrrw t0, frm, t1
  const std::array<uint8_t, 4> csrrwBytes = {0xf3, 0x12, 0x23, 0x00};
  const uint64_t insnAddr = 0x8;
  MacroOp uops;
  arch.predecode(csrrwBytes.data(), csrrwBytes.size(), insnAddr, uops);
  ASSERT_EQ(uops.size(), 1u);
  auto insn = std::static_pointer_cast<Instruction>(uops[0]);
  ASSERT_EQ(insn->getMetadata().opcode, Opcode::RISCV_CSRRW);
  insn->setInstructionAddress(insnAddr);

  // Supply t1 = 1 (RTZ, round towards zero) and execute to raise the
  // PipelineFlush exception
  insn->supplyOperand(0, RegisterValue(1, 8));
  insn->execute();
  ASSERT_TRUE(insn->exceptionEncountered());
  ASSERT_EQ(insn->getException(), InstructionException::PipelineFlush);

  const int originalRoundingMode = fegetround();

  ExceptionHandler handler(core);
  handler.registerException(insn);
  EXPECT_TRUE(handler.tick());

  // Capture then restore the host rounding mode so other tests are unaffected
  const int newRoundingMode = fegetround();
  fesetround(originalRoundingMode);

  EXPECT_EQ(newRoundingMode, FE_TOWARDZERO);
  const ExceptionResult& result = handler.getResult();
  EXPECT_FALSE(result.fatal);
  EXPECT_EQ(result.instructionAddress, insnAddr + 4);
  EXPECT_EQ(result.stateChange.type, OS::ChangeType::REPLACEMENT);
  ASSERT_EQ(result.stateChange.modifiedRegisters.size(), 1u);
  EXPECT_EQ(result.stateChange.modifiedRegisters[0],
            insn->getDestinationRegisters()[0]);
  // frm is held in bits [7:5] of fcsr
  EXPECT_EQ(result.stateChange.modifiedRegisterValues[0].get<uint64_t>(),
            1ull << 5);
}

// Test that a PipelineFlush raised by an instruction other than CSRRW is fatal
TEST_F(RiscVExceptionHandlerTest, pipelineFlush_unsupportedInstruction) {
  setUpCoreMocks();

  // addi raising a PipelineFlush has no handling
  std::shared_ptr<Instruction> insn =
      createExceptionInsn(0x4, InstructionException::PipelineFlush);

  ExceptionHandler handler(core);
  handler.registerException(insn);

  testing::internal::CaptureStdout();
  EXPECT_TRUE(handler.tick());
  testing::internal::GetCapturedStdout();

  EXPECT_TRUE(handler.getResult().fatal);
}

// Test that all RISC-V exception types which aren't handled are fatal, and
// print as expected
TEST_F(RiscVExceptionHandlerTest, printException) {
  setUpCoreMocks();
  // a7 = 0 is not a recognised syscall, so a SupervisorCall is also fatal
  archRegFileSet.set(A7, RegisterValue(0, 8));

  const std::vector<std::pair<InstructionException, std::string>> cases = {
      {InstructionException::None, "unknown (id: 0)"},
      {InstructionException::EncodingUnallocated,
       "unallocated instruction encoding"},
      {InstructionException::ExecutionNotYetImplemented,
       "execution not-yet-implemented"},
      {InstructionException::AliasNotYetImplemented,
       "alias not-yet-implemented"},
      {InstructionException::MisalignedPC, "misaligned program counter"},
      {InstructionException::DataAbort, "data abort"},
      {InstructionException::SupervisorCall, "supervisor call"},
      {InstructionException::HypervisorCall, "hypervisor call"},
      {InstructionException::SecureMonitorCall, "secure monitor call"},
      {InstructionException::NoAvailablePort, "unsupported execution port"},
      {InstructionException::IllegalInstruction, "illegal instruction"},
      // NOTE: the handler currently describes a PipelineFlush raised by an
      // unsupported instruction as an "unknown atomic operation"
      {InstructionException::PipelineFlush, "unknown atomic operation"}};

  ExceptionHandler handler(core);
  for (const auto& [exception, description] : cases) {
    SCOPED_TRACE(description);
    handler.registerException(createExceptionInsn(0x4, exception));

    testing::internal::CaptureStdout();
    EXPECT_TRUE(handler.tick());
    std::string out = testing::internal::GetCapturedStdout();

    EXPECT_TRUE(handler.getResult().fatal);
    EXPECT_THAT(out, HasSubstr("[SimEng:ExceptionHandler:42] Encountered " +
                               description + " exception"));
  }
}

}  // namespace riscv
}  // namespace arch
}  // namespace simeng
