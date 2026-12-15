#pragma once

#include <array>
#include <cfenv>
#include <functional>
#include <unordered_map>

#include "simeng/Instruction.hh"
#include "simeng/arch/riscv/InstructionGroups.hh"
#include "simeng/branchpredictors/BranchPredictor.hh"

namespace simeng {
namespace arch {
namespace riscv {

class Architecture;
struct InstructionMetadata;

namespace RegisterType {
/** The 64-bit general purpose register set. */
const uint8_t GENERAL = 0;
/** The 64-bit bit floating point register set. */
const uint8_t FLOAT = 1;
/** The system registers. */
const uint8_t SYSTEM = 2;

/** A special register value representing the zero register. */
const Register ZERO_REGISTER = {GENERAL, (uint16_t)0};
}  // namespace RegisterType

/** The various exceptions that can be raised by an individual instruction. */
enum class InstructionException {
  None = 0,
  EncodingUnallocated,
  ExecutionNotYetImplemented,
  AliasNotYetImplemented,
  MisalignedPC,
  DataAbort,
  SupervisorCall,
  HypervisorCall,
  SecureMonitorCall,
  NoAvailablePort,
  IllegalInstruction,
  PipelineFlush,
  InstructionAbort
};

/** Masks used for manipulating the insnTypeMetadata associated with a RISC-V
 * Instruction. */
static constexpr uint16_t isStoreMask = 0b1000000000000000;
static constexpr uint16_t isLoadMask = 0b0100000000000000;
static constexpr uint16_t isBranchMask = 0b0010000000000000;
static constexpr uint16_t isMultiplyMask = 0b0001000000000000;
static constexpr uint16_t isDivideMask = 0b0000100000000000;
static constexpr uint16_t isShiftMask = 0b0000010000000000;
static constexpr uint16_t isAtomicMask = 0b0000001000000000;
static constexpr uint16_t isLogicalMask = 0b0000000100000000;
static constexpr uint16_t isCompareMask = 0b0000000010000000;
static constexpr uint16_t isAcquireMask = 0b0000000001000000;
static constexpr uint16_t isReleaseMask = 0b0000000000100000;
static constexpr uint16_t isLoadReservedMask = 0b0000000000010000;
static constexpr uint16_t isStoreCondMask = 0b0000000000001000;
static constexpr uint16_t isConvertMask = 0b0000000000000100;
static constexpr uint16_t isFloatMask = 0b0000000000000010;

/** The maximum number of source registers any supported RISC-V instruction
 * can have. */
const uint8_t MAX_SOURCE_REGISTERS = 3;

/** The maximum number of destination registers any supported RISC-V
 * instruction can have. */
const uint8_t MAX_DESTINATION_REGISTERS = 1;

/** A basic RISC-V implementation of the `Instruction` interface. */
class Instruction : public simeng::Instruction {
 public:
  /** Construct an instruction instance by decoding a provided instruction word.
   */
  Instruction(const Architecture& architecture,
              const InstructionMetadata& metadata);

  /** Construct an instruction instance that raises an exception. */
  Instruction(const Architecture& architecture,
              const InstructionMetadata& metadata,
              InstructionException exception);

  /** Retrieve the source registers this instruction reads. */
  const span<Register> getSourceRegisters() const override;

  /** Retrieve the data contained in the source registers this instruction
   * reads.*/
  const span<RegisterValue> getSourceOperands() const override;

  /** Retrieve the destination registers this instruction will write to.
   * A register value of -1 signifies a Zero Register read, and should not be
   * renamed. */
  const span<Register> getDestinationRegisters() const override;

  /** Override the specified source register with a renamed physical register.
   */
  void renameSource(uint16_t i, Register renamed) override;

  /** Override the specified destination register with a renamed physical
   * register. */
  void renameDestination(uint16_t i, Register renamed) override;

  /** Provide a value for the operand at the specified index. */
  void supplyOperand(uint16_t i, const RegisterValue& value) override;

  /** Check whether the operand at index `i` has had a value supplied. */
  bool isOperandReady(int index) const override;

  /** Retrieve register results. */
  const span<RegisterValue> getResults() const override;

  /** Generate memory addresses this instruction wishes to access. */
  span<const memory::MemoryAccessTarget> generateAddresses() override;

  /** Provide data from a requested memory address. */
  void supplyData(uint64_t address, const RegisterValue& data) override;

  /** Is this a store address operation (a subcategory of store operations which
   * deal with the generation of store addresses to store data at)? */
  bool isStoreAddress() const override;

  /** Is this a store data operation (a subcategory of store operations which
   * deal with the supply of data to be stored)? */
  bool isStoreData() const override;

  /** Is this a load operation? */
  bool isLoad() const override;

  /** Is this a branch operation? */
  bool isBranch() const override;

  /** Is this a store-conditional operation? */
  bool isStoreCond() const override;

  /** Is this a load-reserved operation? */
  bool isLoadReserved() const override;

  /** Is this an atomic operation? */
  bool isAtomic() const override;

  /** Does this instruction enforce acquire semantics? */
  bool isAcquire() const override;

  /** Does this instruction enforce release semantics? */
  bool isRelease() const override;

  /** Is this a prefetch operation? */
  bool isPrefetch() const override;

  /** Retrieve the instruction group this instruction belongs to. */
  uint16_t getGroup() const override;

  /** Check whether all operand values have been supplied, and the instruction
   * is ready to execute. */
  bool canExecute() const override;

  /** Execute the instruction. */
  void execute() override;

  /** Get this instruction's supported set of ports. */
  const std::vector<uint16_t>& getSupportedPorts() override;

  /** Set this instruction's execution information including it's execution
   * latency and throughput, and the set of ports which support it. */
  void setExecutionInfo(const ExecutionInfo& info) override;

  /** Retrieve the instruction's metadata. */
  const InstructionMetadata& getMetadata() const;

  /** Retrieve the instruction's associated architecture. */
  const Architecture& getArchitecture() const;

  /** Update the result register for a conditional store instruction. */
  void updateCondStoreResult(const bool success) override;

  /** Retrieve the identifier for the first exception that occurred during
   * processing this instruction. */
  InstructionException getException() const;

 private:
  /** Process the instruction's metadata to determine source/destination
   * registers. */
  void decode();

  /** For instructions with a valid rm field, extract the rm value and change
   * the CPP rounding mode accordingly, then call the function "operation"
   * before reverting the CPP rounding mode to its initial value. "Operation"
   * should contain the entire execution logic of the instruction */
  void setStaticRoundingModeThen(std::function<void(void)> operation);

  /** Generate an ExecutionNotYetImplemented exception. */
  void executionNYI();

  /** A reference to the ISA instance this instruction belongs to. */
  const Architecture& architecture_;

  /** A reference to the decoding metadata for this instruction. */
  const InstructionMetadata& metadata_;

  /** An array of source registers. */
  std::array<Register, MAX_SOURCE_REGISTERS> sourceRegisters_;

  /** The number of source registers this instruction reads from. */
  uint8_t sourceRegisterCount_ = 0;

  /** An array of destination registers. */
  std::array<Register, MAX_DESTINATION_REGISTERS> destinationRegisters_;

  /** The number of destination registers this instruction writes to. */
  uint8_t destinationRegisterCount_ = 0;

  /** An array of provided operand values. Each entry corresponds to a
   * `sourceRegisters` entry. */
  std::array<RegisterValue, MAX_SOURCE_REGISTERS> sourceValues_;

  /** The immediate source operand for which there is only ever one. Remains 0
   * if unused. */
  int64_t sourceImm_ = 0;

  /** An array of generated output results. Each entry corresponds to a
   * `destinationRegisters` entry. */
  std::array<RegisterValue, MAX_DESTINATION_REGISTERS> results_;

  /** The current exception state of this instruction. */
  InstructionException exception_ = InstructionException::None;

  /** The number of source operands that have not yet had values supplied. Used
   * to determine execution readiness. */
  uint16_t sourceOperandsPending_ = 0;

  /** Used to denote what type of instruction this is. Each bit is set using the
   * `is...Mask` constants above, representing a unique identifier such as
   * `isLoad` or `isMultiply` etc. */
  uint32_t insnTypeMetadata_ = 0;
};

}  // namespace riscv
}  // namespace arch
}  // namespace simeng
