#include "simeng/arch/aarch64/Instruction.hh"
#include <algorithm>
#include <cassert>
#include <vector>

#include "InstructionMetadata.hh"

namespace simeng {
namespace arch {
namespace aarch64 {

Instruction::Instruction(const Architecture& architecture,
                         const InstructionMetadata& metadata,
                         MicroOpInfo microOpInfo)
    : architecture_(architecture),
      metadata_(metadata),
      exception_(metadata.getMetadataException()) {
  exceptionEncountered_ = metadata.getMetadataExceptionEncountered();
  isMicroOp_ = microOpInfo.isMicroOp;
  microOpcode_ = microOpInfo.microOpcode;
  dataSize_ = microOpInfo.dataSize;
  isLastMicroOp_ = microOpInfo.isLastMicroOp;
  microOpIndex_ = microOpInfo.microOpIndex;
  decode();
}

Instruction::Instruction(const Architecture& architecture,
                         const InstructionMetadata& metadata,
                         InstructionException exception)
    : architecture_(architecture), metadata_(metadata) {
  exception_ = exception;
  exceptionEncountered_ = true;
}

const span<Register> Instruction::getSourceRegisters() const {
  return {const_cast<Register*>(sourceRegisters_.data()), sourceRegisterCount_};
}

const span<RegisterValue> Instruction::getSourceOperands() const {
  return {const_cast<RegisterValue*>(sourceValues_.data()),
          sourceRegisterCount_};
}

const span<Register> Instruction::getDestinationRegisters() const {
  return {const_cast<Register*>(destinationRegisters_.data()),
          destinationRegisterCount_};
}

void Instruction::renameSource(uint16_t i, Register renamed) {
  sourceRegisters_[i] = renamed;
}

void Instruction::renameDestination(uint16_t i, Register renamed) {
  destinationRegisters_[i] = renamed;
}

void Instruction::supplyOperand(uint16_t i, const RegisterValue& value) {
  assert(!canExecute() &&
         "Attempted to provide an operand to a ready-to-execute instruction");
  assert(value.size() > 0 &&
         "Attempted to provide an uninitialised RegisterValue");

  sourceValues_[i] = value;
  sourceOperandsPending_--;
}

bool Instruction::isOperandReady(int index) const {
  return static_cast<bool>(sourceValues_[index]);
}

const span<RegisterValue> Instruction::getResults() const {
  return {const_cast<RegisterValue*>(results_.data()),
          destinationRegisterCount_};
}

void Instruction::supplyData(uint64_t address, const RegisterValue& data) {
  for (size_t i = 0; i < memoryAddresses_.size(); i++) {
    if ((memoryAddresses_[i].vaddr & 0x00ffffffffffffffull) == address && 
      !memoryData_[i]) {
      if (!data) {
        // Raise exception for failed read
        // TODO: Move this logic to caller and distinguish between different
        // memory faults (e.g. bus error, page fault, seg fault)
        exception_ = InstructionException::DataAbort;
        exceptionEncountered_ = true;
        memoryData_[i] = RegisterValue(0, memoryAddresses_[i].size);
      } else {
        memoryData_[i] = data;
      }
      dataPending_--;
      return;
    }
  }
}

bool Instruction::isStoreAddress() const {
  return (insnTypeMetadata_ & isStoreAddressMask);
}

bool Instruction::isStoreData() const {
  return (insnTypeMetadata_ & isStoreDataMask);
}

bool Instruction::isLoad() const { return (insnTypeMetadata_ & isLoadMask); }

bool Instruction::isBranch() const { return (insnTypeMetadata_ & isBranchMask); }

bool Instruction::isStoreCond() const {
  return (insnTypeMetadata_ & isStoreCondMask);
}

bool Instruction::isLoadReserved() const {
  return (insnTypeMetadata_ & isLoadReservedMask);
}

bool Instruction::isAtomic() const { return (insnTypeMetadata_ & isAtomicMask); }

bool Instruction::isAcquire() const {
  return (insnTypeMetadata_ & isAcquireMask);
}

bool Instruction::isRelease() const {
  return (insnTypeMetadata_ & isReleaseMask);
}

bool Instruction::isPrefetch() const {
  return (insnTypeMetadata_ & isPrefetchMask);
}

uint16_t Instruction::getGroup() const {
  // Use identifiers to decide instruction group
  // Set base
  uint16_t base = InstructionGroups::INT;
  if ((insnTypeMetadata_ & isScalarDataMask))
    base = InstructionGroups::SCALAR;
  else if ((insnTypeMetadata_ & isVectorDataMask))
    base = InstructionGroups::VECTOR;
  else if ((insnTypeMetadata_ & isSVEDataMask))
    base = InstructionGroups::SVE;
  else if ((insnTypeMetadata_ & isSMEDataMask))
    base = InstructionGroups::SME;

  if ((insnTypeMetadata_ & isLoadMask)) return base + 10;
  if ((insnTypeMetadata_ & isStoreAddressMask)) return base + 11;
  if ((insnTypeMetadata_ & isStoreDataMask)) return base + 12;
  if ((insnTypeMetadata_ & isBranchMask)) return InstructionGroups::BRANCH;
  if ((insnTypeMetadata_ & isPredicateMask)) return InstructionGroups::PREDICATE;
  if ((insnTypeMetadata_ & isDivideOrSqrtMask)) return base + 9;
  if ((insnTypeMetadata_ & isMultiplyMask)) return base + 8;
  if ((insnTypeMetadata_ & isConvertMask)) return base + 7;
  if ((insnTypeMetadata_ & isCompareMask)) return base + 6;
  if ((insnTypeMetadata_ & isLogicalMask)) {
    if ((insnTypeMetadata_ & isNoShiftMask)) return base + 5;
    return base + 4;
  }
  if ((insnTypeMetadata_ & isNoShiftMask)) return base + 3;
  return base + 2;  // Default return is {Data type}_SIMPLE_ARTH
}

bool Instruction::canExecute() const { return (sourceOperandsPending_ == 0); }

const std::vector<uint16_t>& Instruction::getSupportedPorts() {
  if (supportedPorts_.size() == 0) {
    exception_ = InstructionException::NoAvailablePort;
    exceptionEncountered_ = true;
  }
  return supportedPorts_;
}

void Instruction::setExecutionInfo(const ExecutionInfo& info) {
  if ((insnTypeMetadata_ & isLoadMask) ||
      (insnTypeMetadata_ & isStoreAddressMask)) {
    lsqExecutionLatency_ = info.latency;
  } else {
    latency_ = info.latency;
  }
  stallCycles_ = info.stallCycles;
  supportedPorts_ = info.ports;
}

const InstructionMetadata& Instruction::getMetadata() const {
  return metadata_;
}

const Architecture& Instruction::getArchitecture() const {
  return architecture_;
}

void Instruction::updateCondStoreResult(const bool success) {
  assert((insnTypeMetadata_ & isStoreCondMask) &&
         "[SimEng:Instruction] Attempted to update the result register of a "
         "non-conditional-store instruction.");
  // The status register is 0 if the store succeeded and 1 if it failed
  results_[0] = RegisterValue(static_cast<uint64_t>(!success), 8);
  condResultReady_ = true;
}

InstructionException Instruction::getException() const { return exception_; }

}  // namespace aarch64
}  // namespace arch
}  // namespace simeng
