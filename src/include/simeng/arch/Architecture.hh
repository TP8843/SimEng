#pragma once

#include <tuple>
#include <vector>

#include "simeng/Core.hh"
#include "simeng/Instruction.hh"
#include "simeng/OS/SyscallHandler.hh"
#include "simeng/branchpredictors/BranchPredictor.hh"
#include "simeng/memory/MemoryInterface.hh"
#include "simeng/arch/ExceptionHandler.hh"

namespace simeng {

using MacroOp = std::vector<std::shared_ptr<Instruction>>;

namespace arch {

/** An abstract Instruction Set Architecture (ISA) definition. Each supported
 * ISA should provide a derived implementation of this class. */
class Architecture {
 public:
  virtual ~Architecture() {};

  /** Attempt to pre-decode from `bytesAvailable` bytes of instruction memory.
   * Writes into the supplied macro-op vector, and returns the number of bytes
   * consumed to produce it; a value of 0 indicates too few bytes were present
   * for a valid decoding. */
  virtual uint8_t predecode(const uint8_t* ptr, uint16_t bytesAvailable,
                            uint64_t instructionAddress,
                            MacroOp& output) const = 0;

  /** Returns a zero-indexed register tag for a system register encoding. */
  virtual int32_t getSystemRegisterTag(uint16_t reg) const = 0;

  /** Returns the number of system registers that have a mapping */
  virtual uint16_t getNumSystemRegisters() const = 0;

  /** Returns the maximum size of a valid instruction in bytes. */
  virtual uint8_t getMaxInstructionSize() const = 0;

  /** Returns the minimum size of a valid instruction in bytes. */
  virtual uint8_t getMinInstructionSize() const = 0;

  /** Creates a macro-op for a fetch fault at the given address. */
  virtual void createFetchFaultMacroOp(uint64_t address,
                                       MacroOp& output) const = 0;

  /** Updates System registers of any system-based timers. */
  virtual void updateSystemTimerRegisters(RegisterFileSet* regFile,
                                          const uint64_t iterations) const = 0;

  /** After a context switch, update any required variables. */
  virtual void updateAfterContextSwitch(
      const simeng::OS::cpuContext& context) const = 0;

 protected:
  /** A Capstone decoding library handle, for decoding instructions. */
  csh capstoneHandle_;

  /** A mapping from system register encoding to a zero-indexed tag. */
  std::unordered_map<uint16_t, uint16_t> systemRegisterMap_;

  /** A map to hold the relationship between instruction groups and
   * user-defined execution information. */
  std::unordered_map<uint16_t, ExecutionInfo> groupExecutionInfo_;

  /** A map to hold the relationship between instruction opcode and
   * user-defined execution information. */
  std::unordered_map<uint16_t, ExecutionInfo> opcodeExecutionInfo_;
};

}  // namespace arch
}  // namespace simeng
