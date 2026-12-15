#pragma once

#include <forward_list>
#include <queue>
#include <unordered_map>

#include "simeng/arch/Architecture.hh"
#include "simeng/arch/aarch64/MicroDecoder.hh"

using csh = size_t;

namespace simeng {
namespace arch {
namespace aarch64 {

/* A basic Armv9.2-a implementation of the `Architecture` interface. */
class Architecture : public arch::Architecture {
 public:
  Architecture(ryml::ConstNodeRef config = config::SimInfo::getConfig());

  ~Architecture();

  /** Pre-decode instruction memory into a macro-op of `Instruction`
   * instances. Returns the number of bytes consumed to produce it (always 4),
   * and writes into the supplied macro-op vector. */
  uint8_t predecode(const uint8_t* ptr, uint16_t bytesAvailable,
                    uint64_t instructionAddress,
                    MacroOp& output) const override;

  /** Returns a zero-indexed register tag for a system register encoding.
   * Returns -1 in the case that the system register has no mapping. */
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

  /** Retrieve an ExecutionInfo object for the requested instruction. If a
   * opcode-based override has been defined for the latency and/or
   * port information, return that instead of the group-defined execution
   * information. */
  virtual ExecutionInfo getExecutionInfo(const Instruction& insn) const;

  /** Returns the current vector length set by the provided configuration. */
  uint64_t getVectorLength() const;

  /** Returns the current streaming vector length set by the provided
   * configuration. */
  uint64_t getStreamingVectorLength() const;

  /** Returns the current value of SVCRval_. */
  uint64_t getSVCRval() const;

  /** Returns if SVE Streaming Mode is enabled. */
  bool isStreamingModeEnabled() const;

  /** Returns if the SME ZA Register is enabled. */
  bool isZARegisterEnabled() const;

  /** Update the value of SVCRval_. */
  void setSVCRval(const uint64_t newVal) const;

  void updateAfterContextSwitch(
      const simeng::OS::cpuContext& context) const override;

 private:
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

  /** A reference to a micro decoder object to split macro operations. */
  std::unique_ptr<MicroDecoder> microDecoder_;

  /** The vector length used by the SVE extension in bits. */
  uint64_t VL_;

  /** The streaming vector length used by the SME extension in bits. */
  uint64_t SVL_;

  /** A copy of the value of the SVCR system register. */
  mutable uint64_t SVCRval_ = 0;

  /** System Register of Virtual Counter Timer. */
  simeng::Register VCTreg_;

  /** System Register of Processor Cycle Counter. */
  simeng::Register PCCreg_;

  /** Modulo component used to define the frequency at which the VCT is updated.
   */
  double vctModulo_;
};

}  // namespace aarch64
}  // namespace arch
}  // namespace simeng
