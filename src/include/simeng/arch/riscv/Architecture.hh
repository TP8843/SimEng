#pragma once

#include <forward_list>
#include <unordered_map>

#include "simeng/arch/Architecture.hh"
#include "simeng/arch/riscv/Instruction.hh"

using csh = size_t;

namespace simeng {
namespace arch {
namespace riscv {

/* A basic RISC-V implementation of the `Architecture` interface. */
class Architecture : public arch::Architecture {
 public:
  Architecture(ryml::ConstNodeRef config = config::SimInfo::getConfig());

  ~Architecture();

  /** Pre-decode instruction memory into a macro-op of `Instruction`
   * instances. Returns the number of bytes consumed to produce it (0 if
   * failure), and writes into the supplied macro-op vector. */
  uint8_t predecode(const uint8_t* ptr, uint16_t bytesAvailable,
                    uint64_t instructionAddress,
                    MacroOp& output) const override;

  /** Returns a zero-indexed register tag for a system register encoding. */
  int32_t getSystemRegisterTag(uint16_t reg) const override;

  /** Returns the number of system registers that have a mapping */
  uint16_t getNumSystemRegisters() const override;
  
  /** Returns the maximum size of a valid instruction in bytes. */
  uint8_t getMaxInstructionSize() const override;

  /** Returns the minimum size of a valid instruction in bytes. */
  uint8_t getMinInstructionSize() const override;

  /** Creates a macro-op for a fetch fault at the given address. */
  void createFetchFaultMacroOp(uint64_t address,
                               MacroOp& output) const override;

  /** Updates System registers of any system-based timers. */
  void updateSystemTimerRegisters(RegisterFileSet* regFile,
                                  const uint64_t iterations) const override;

  /** Updates the architecture state after a context switch. */
  void updateAfterContextSwitch(
      const simeng::OS::cpuContext& context) const override;

 private:
  /** Retrieve an ExecutionInfo object for the requested instruction. If a
   * opcode-based override has been defined for the latency and/or
   * port information, return that instead of the group-defined execution
   * information. */
  ExecutionInfo getExecutionInfo(const Instruction& insn) const;

  /** A decoding cache, mapping an instruction word to a previously decoded
   * instruction. Instructions are added to the cache as they're decoded, to
   * reduce the overhead of future decoding. */
  mutable std::unordered_map<uint32_t, Instruction> decodeCache_;

  /** A decoding metadata cache, mapping an instruction word to a previously
   * decoded instruction metadata bundle. Metadata is added to the cache as it's
   * decoded, to reduce the overhead of future decoding. */
  mutable std::forward_list<InstructionMetadata> metadataCache_;

  /** Metadata shared by every fetch-fault instruction (no encoding: the
   * bytes couldn't be fetched). Instructions hold a reference to their
   * metadata, so it lives as long as the Architecture. */
  const InstructionMetadata* fetchFaultMetadata_ = nullptr;

  /** System Register of Processor Cycle Counter. */
  simeng::Register cycleSystemReg_;

  /** A mask used to determine if an address has the correct byte alignment */
  uint8_t addressAlignmentMask_;

  /** Minimum number of bytes that can represent an instruction */
  uint8_t minInsnLength_;
};

}  // namespace riscv
}  // namespace arch
}  // namespace simeng
