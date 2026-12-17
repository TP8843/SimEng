#pragma once

#include "gmock/gmock.h"
#include "simeng/Instruction.hh"
#include "simeng/arch/aarch64/Instruction.hh"

namespace simeng {

/** Mock implementation of the `Instruction` interface. */
class MockInstruction : public Instruction {
 public:
  MOCK_CONST_METHOD0(getSourceRegisters, const span<Register>());
  MOCK_CONST_METHOD0(getSourceOperands, const span<RegisterValue>());
  MOCK_CONST_METHOD0(getDestinationRegisters, const span<Register>());
  MOCK_METHOD2(renameSource, void(uint16_t i, Register renamed));
  MOCK_METHOD2(renameDestination, void(uint16_t i, Register renamed));
  MOCK_METHOD2(supplyOperand, void(uint16_t i, const RegisterValue& value));
  MOCK_CONST_METHOD1(isOperandReady, bool(int i));
  MOCK_CONST_METHOD0(canExecute, bool());
  MOCK_METHOD0(execute, void());
  MOCK_CONST_METHOD0(getResults, const span<RegisterValue>());
  MOCK_CONST_METHOD1(hasData, bool(uint16_t));
  MOCK_METHOD0(generateAddresses, span<const memory::MemoryAccessTarget>());
  MOCK_METHOD2(supplyData, void(uint64_t address, const RegisterValue& data));
  MOCK_CONST_METHOD0(getGeneratedAddresses,
                     span<const memory::MemoryAccessTarget>());
  MOCK_METHOD1(setMemoryAddresses,
      void(const std::vector<memory::MemoryAccessTarget>& addresses));
  MOCK_CONST_METHOD0(getData, span<const RegisterValue>());

  MOCK_CONST_METHOD0(getBranchType, BranchType());
  MOCK_CONST_METHOD0(getKnownOffset, int64_t());

  MOCK_CONST_METHOD0(isStoreAddress, bool());
  MOCK_CONST_METHOD0(isStoreData, bool());
  MOCK_CONST_METHOD0(isLoad, bool());
  MOCK_CONST_METHOD0(isBranch, bool());
  MOCK_CONST_METHOD0(isAtomic, bool());
  MOCK_CONST_METHOD0(isAcquire, bool());
  MOCK_CONST_METHOD0(isRelease, bool());
  MOCK_CONST_METHOD0(isLoadReserved, bool());
  MOCK_CONST_METHOD0(isStoreCond, bool());
  MOCK_CONST_METHOD0(isPrefetch, bool());
  MOCK_CONST_METHOD0(getGroup, uint16_t());

  MOCK_METHOD0(getSupportedPorts, const std::vector<uint16_t>&());

  MOCK_METHOD1(setExecutionInfo, void(const ExecutionInfo& info));

  MOCK_METHOD1(updateCondStoreResult, void(const bool success));

  void delegateExecute() {
    ON_CALL(*this, execute).WillByDefault([this]() { executed_ = true; });
  }

  void delegateSupplyData() {
    ON_CALL(*this, supplyData)
        .WillByDefault([this](uint64_t address, const RegisterValue& data) {
          dataPending_--;
        });
  }

  void setBranchResults(bool wasTaken, uint64_t targetAddress) {
    branchTaken_ = wasTaken;
    branchAddress_ = targetAddress;
  }

  void setExecuted(bool executed) { executed_ = executed; }

  void setExceptionEncountered(bool exceptionEncountered) {
    exceptionEncountered_ = exceptionEncountered;
  }

  void setDataPending(uint16_t value) { dataPending_ = value; }

  void setMicroOpIndex(int index) { microOpIndex_ = index; }

  void setLatency(uint16_t cycles) { latency_ = cycles; }

  void setLSQLatency(uint16_t cycles) { lsqExecutionLatency_ = cycles; }

  void setStallCycles(uint16_t cycles) { stallCycles_ = cycles; }

  void setIsMicroOp(bool isMicroOp) { isMicroOp_ = isMicroOp; }

  void setIsLastMicroOp(bool isLastOp) { isLastMicroOp_ = isLastOp; }
};

}  // namespace simeng
