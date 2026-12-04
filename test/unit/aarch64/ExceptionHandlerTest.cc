#include "../ConfigInit.hh"
#include "../MockCore.hh"
#include "../MockInstruction.hh"
#include "../MockMemoryInterface.hh"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "simeng/ArchitecturalRegisterFileSet.hh"
#include "simeng/arch/aarch64/Architecture.hh"
#include "simeng/arch/aarch64/ExceptionHandler.hh"
#include "simeng/arch/aarch64/Instruction.hh"

namespace simeng {
namespace arch {
namespace aarch64 {

using ::testing::_;
using ::testing::AnyNumber;
using ::testing::HasSubstr;
using ::testing::Not;
using ::testing::Return;
using ::testing::ReturnRef;

class AArch64ExceptionHandlerTest : public ::testing::Test {
 public:
  AArch64ExceptionHandlerTest()
      : arch(),
        physRegFileSet(config::SimInfo::getArchRegStruct()),
        archRegFileSet(physRegFileSet),
        core() {}

 protected:
  ConfigInit configInit = ConfigInit(config::ISA::AArch64, "");

  Architecture arch;

  RegisterFileSet physRegFileSet;
  ArchitecturalRegisterFileSet archRegFileSet;

  MockCore core;

  // fdivr z1.s, p0/m, z1.s, z0.s --- Just need a valid instruction to hijack
  const std::array<uint8_t, 4> validInstrBytes = {0x01, 0x80, 0x8c, 0x65};

  /** Helper constants for AArch64 general-purpose registers. */
  static constexpr Register R0 = {RegisterType::GENERAL, 0};
  static constexpr Register R1 = {RegisterType::GENERAL, 1};
  static constexpr Register R2 = {RegisterType::GENERAL, 2};
  static constexpr Register R3 = {RegisterType::GENERAL, 3};
  static constexpr Register R4 = {RegisterType::GENERAL, 4};
  static constexpr Register R5 = {RegisterType::GENERAL, 5};
  static constexpr Register R8 = {RegisterType::GENERAL, 8};

  /** Core ID and thread ID reported by the mocked core. */
  static constexpr uint16_t coreId = 3;
  static constexpr uint64_t tid = 42;

  /** Create an instruction which raises the given `exception`, located at
   * `insnAddr`. For a SupervisorCall, the syscall itself is defined by the
   * values in `archRegFileSet` (x8 = syscall number, x0-x5 = arguments). */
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

  /** Configure the mocked core getters used whilst handling a syscall. They
   * may be called any number of times (e.g. printException() queries the
   * thread ID on every line), so don't constrain the call counts. */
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

// The following exceptions are tested in /test/regression/aarch64/Exception.cc
// - InstructionException::StreamingModeUpdate,
// - InstructionException::ZAregisterStatusUpdate,
// - InstructionException::SMZAUpdate
// All system calls are tested in /test/regression/aarch64/Syscall.cc

// Test that uname syscall is processed sucessfully
TEST_F(AArch64ExceptionHandlerTest, testSyscall_uname) {
  // Create ExceptionHandler
  ExceptionHandler handler(core);

  const uint64_t insnAddr = 0x4;
  std::shared_ptr<Instruction> insn = createExceptionInsn(insnAddr);
  
  // Setup register file for `uname` syscall (chosen as minimal functionality)
  archRegFileSet.set(R0, RegisterValue(1234, 8));
  archRegFileSet.set(R8, RegisterValue(160, 8));

  // Register `uname` syscall to handler
  handler.registerException(insn);

  setUpCoreMocks();
  
  EXPECT_TRUE(handler.tick());
  ExceptionResult result = handler.getResult();

  EXPECT_FALSE(result.fatal);
  EXPECT_EQ(result.instructionAddress, insnAddr + 4);
  EXPECT_EQ(result.stateChange.type, OS::ChangeType::REPLACEMENT);
  std::vector<Register> modRegs = {R0};
  EXPECT_EQ(result.stateChange.modifiedRegisters, modRegs);
  std::vector<RegisterValue> modRegVals = {{0ull, 8}};
  EXPECT_EQ(result.stateChange.modifiedRegisterValues, modRegVals);
  std::vector<memory::MemoryAccessTarget> modMemTargets = {
      {1234, 6},
      {1234 + 65, 25},
      {1234 + (65 * 2), 7},
      {1234 + (65 * 3), 39},
      {1234 + (65 * 4), 8}};
  EXPECT_EQ(result.stateChange.memoryAddresses, modMemTargets);
  std::vector<RegisterValue> modMemVals = {
      RegisterValue("Linux"), RegisterValue("simeng.hpc.cs.bris.ac.uk"),
      RegisterValue("4.14.0"),
      RegisterValue("#1 SimEng Mon Apr 29 16:28:37 UTC 2019"),
      RegisterValue("aarch64")};
  EXPECT_EQ(result.stateChange.memoryAddressValues, modMemVals);
}

// Test that a syscall handled by SimOS is forwarded, waited on, and completed
TEST_F(AArch64ExceptionHandlerTest, forwardedSyscall_write) {
    const uint64_t insnAddr = 0x4;
    std::shared_ptr<Instruction> insn = createExceptionInsn(insnAddr);
  
    // Setup register file for `write` syscall
    // write(fd = 1, buf = 0x1000, count = 13)
    archRegFileSet.set(R8, RegisterValue(64, 8));
    archRegFileSet.set(R0, RegisterValue(1, 8));
    archRegFileSet.set(R1, RegisterValue(0x1000, 8));
    archRegFileSet.set(R2, RegisterValue(13, 8));
  
    // Register syscall
    ExceptionHandler handler(core);
    handler.registerException(insn);

    setUpCoreMocks();
  
    // Handler should send syscall to OS
    std::vector<OS::SyscallInfo> sent;
    EXPECT_CALL(core, sendSyscall(testing::_)).Times(1)
        .WillOnce([&sent](OS::SyscallInfo info) { sent.push_back(info); });

    // Tick should return false as exception waits on OS
    EXPECT_FALSE(handler.tick());

    // Check that the syscall was sent correctly
    ASSERT_EQ(sent.size(), 1u);
    EXPECT_EQ(sent[0].syscallId, 64);
    EXPECT_EQ(sent[0].coreId, 3);
    EXPECT_EQ(sent[0].threadId, 42);
    EXPECT_EQ(sent[0].registerArguments[0], RegisterValue(1, 8));
    EXPECT_EQ(sent[0].registerArguments[1], RegisterValue(0x1000, 8));
    EXPECT_EQ(sent[0].registerArguments[2], RegisterValue(13, 8));
    EXPECT_EQ(sent[0].ret, R0);

    // No result until response from OS
    EXPECT_FALSE(handler.tick());

    // Send reply from OS (13 bytes written)
    handler.processSyscallResult({false, false, 64, 3, {
        OS::ChangeType::REPLACEMENT, {R0}, {RegisterValue(13, 8)}}});
    EXPECT_TRUE(handler.tick());

    // Check result
    const ExceptionResult& result = handler.getResult();
    EXPECT_FALSE(result.fatal);
    EXPECT_FALSE(result.idleAfterSyscall);
    EXPECT_EQ(result.instructionAddress, insnAddr + 4);
    EXPECT_EQ(result.stateChange.modifiedRegisters, std::vector<Register>{R0});
    EXPECT_EQ(result.stateChange.modifiedRegisterValues, std::vector<RegisterValue>{RegisterValue(13, 8)});

}

// Test that a forwarded syscall whose result asks for the core to go idle
// (e.g. sched_yield) passes that request through in the exception result
TEST_F(AArch64ExceptionHandlerTest, forwardedSyscall_idleAfterSyscall) {
  const uint64_t insnAddr = 0x4;
  std::shared_ptr<Instruction> insn = createExceptionInsn(insnAddr);

  // sched_yield()
  archRegFileSet.set(R8, RegisterValue(124, 8));
  setUpCoreMocks();

  std::vector<OS::SyscallInfo> sent;
  EXPECT_CALL(core, sendSyscall(_))
      .WillOnce([&sent](OS::SyscallInfo info) { sent.push_back(info); });

  ExceptionHandler handler(core);
  handler.registerException(insn);

  // Forwarded to SimOS, waiting on the result
  EXPECT_FALSE(handler.tick());
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].syscallId, 124u);

  // SimOS replies that the core should go idle once the syscall completes
  handler.processSyscallResult(
      {false, true, 124, coreId,
       {OS::ChangeType::REPLACEMENT, {R0}, {RegisterValue(0, 8)}}});
  EXPECT_TRUE(handler.tick());

  const ExceptionResult& result = handler.getResult();
  EXPECT_FALSE(result.fatal);
  EXPECT_TRUE(result.idleAfterSyscall);
  EXPECT_EQ(result.instructionAddress, insnAddr + 4);
  EXPECT_EQ(result.stateChange.modifiedRegisters, std::vector<Register>{R0});
  EXPECT_EQ(result.stateChange.modifiedRegisterValues,
            std::vector<RegisterValue>{RegisterValue(0, 8)});
}

// Test that a fatal result for futex with an unsupported operation is fatal and
// reports the unsupported arguments
TEST_F(AArch64ExceptionHandlerTest, forwardedSyscall_fatalUnsupportedFutexOp) {
  const uint64_t insnAddr = 0x4;
  std::shared_ptr<Instruction> insn = createExceptionInsn(insnAddr);

  // futex(uaddr = 0x2000, op = 0 /* FUTEX_WAIT */)
  // Only op 129 (FUTEX_WAKE_PRIVATE) is supported
  archRegFileSet.set(R8, RegisterValue(98, 8));
  archRegFileSet.set(R0, RegisterValue(0x2000, 8));
  archRegFileSet.set(R1, RegisterValue(0, 8));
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
TEST_F(AArch64ExceptionHandlerTest, forwardedSyscall_fatalSupportedFutexOp) {
  const uint64_t insnAddr = 0x4;
  std::shared_ptr<Instruction> insn = createExceptionInsn(insnAddr);

  // futex(uaddr = 0x2000, op = 129 /* FUTEX_WAKE_PRIVATE */)
  archRegFileSet.set(R8, RegisterValue(98, 8));
  archRegFileSet.set(R0, RegisterValue(0x2000, 8));
  archRegFileSet.set(R1, RegisterValue(129, 8));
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

// Test that mbind is forwarded to SimOS (it was previously missing from the
// forwarded syscall list), and that all six argument registers are passed on
TEST_F(AArch64ExceptionHandlerTest, forwardedSyscall_mbindAllArguments) {
  const uint64_t insnAddr = 0x4;
  std::shared_ptr<Instruction> insn = createExceptionInsn(insnAddr);

  // mbind(addr, len, mode, nodemask, maxnode, flags)
  archRegFileSet.set(R8, RegisterValue(235, 8));
  archRegFileSet.set(R0, RegisterValue(0x10000, 8));
  archRegFileSet.set(R1, RegisterValue(0x4000, 8));
  archRegFileSet.set(R2, RegisterValue(1, 8));
  archRegFileSet.set(R3, RegisterValue(0x3000, 8));
  archRegFileSet.set(R4, RegisterValue(64, 8));
  archRegFileSet.set(R5, RegisterValue(2, 8));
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
  EXPECT_EQ(sent[0].ret, R0);

  // Complete the syscall
  handler.processSyscallResult(
      {false, false, 235, coreId,
       {OS::ChangeType::REPLACEMENT, {R0}, {RegisterValue(0, 8)}}});
  EXPECT_TRUE(handler.tick());
  EXPECT_FALSE(handler.getResult().fatal);
  EXPECT_EQ(handler.getResult().instructionAddress, insnAddr + 4);
}

// Test that an unrecognised syscall is not forwarded to SimOS, and is fatal
TEST_F(AArch64ExceptionHandlerTest, unrecognisedSyscall) {
  const uint64_t insnAddr = 0x4;
  std::shared_ptr<Instruction> insn = createExceptionInsn(insnAddr);

  // Syscall number with no handling in SimEng
  archRegFileSet.set(R8, RegisterValue(999, 8));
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

// Test that all AArch64 exception types which aren't handled are fatal, and
// print as expected
TEST_F(AArch64ExceptionHandlerTest, printException) {
  setUpCoreMocks();
  // x8 = 0 is not a recognised syscall, so a SupervisorCall is also fatal
  archRegFileSet.set(R8, RegisterValue(0, 8));

  // The StreamingModeUpdate, ZAregisterStatusUpdate and SMZAUpdate cases are
  // only fatal here because the hijacked instruction isn't an MSR to SVCR.
  // Their successful handling is tested in /test/regression/aarch64/Exception.cc
  const std::vector<std::pair<InstructionException, std::string>> cases = {
      {InstructionException::None, "unknown (id: 0)"},
      {InstructionException::EncodingUnallocated, "unallocated instruction encoding"},
      {InstructionException::ExecutionNotYetImplemented,
       "execution not-yet-implemented"},
      {InstructionException::MisalignedPC, "misaligned program counter"},
      {InstructionException::DataAbort, "data abort"},
      {InstructionException::SupervisorCall, "supervisor call"},
      {InstructionException::HypervisorCall, "hypervisor call"},
      {InstructionException::SecureMonitorCall, "secure monitor call"},
      {InstructionException::NoAvailablePort, "unsupported execution port"},
      {InstructionException::UnmappedSysReg, "unmapped system register"},
      {InstructionException::StreamingModeUpdate, "streaming mode update"},
      {InstructionException::ZAregisterStatusUpdate,
       "ZA register status update"},
      {InstructionException::SMZAUpdate,
       "streaming mode & ZA register status update"},
      {InstructionException::ZAdisabled,
       "ZA register access attempt when disabled"},
      {InstructionException::SMdisabled,
       "SME execution attempt when streaming mode disabled"}};

  // The AArch64 handler includes the thread ID in its output prefix
  const std::string prefix =
      "[SimEng:ExceptionHandler:" + std::to_string(tid) + "] Encountered ";

  ExceptionHandler handler(core);
  for (const auto& [exception, description] : cases) {
    SCOPED_TRACE(description);
    handler.registerException(createExceptionInsn(0x4, exception));

    testing::internal::CaptureStdout();
    EXPECT_TRUE(handler.tick());
    std::string out = testing::internal::GetCapturedStdout();

    EXPECT_TRUE(handler.getResult().fatal);
    EXPECT_THAT(out, HasSubstr(prefix + description + " exception"));
  }
}

}  // namespace aarch64
}  // namespace arch
}  // namespace simeng