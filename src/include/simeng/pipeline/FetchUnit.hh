#pragma once

#include <deque>
#include <memory>
#include <optional>

#include "simeng/arch/Architecture.hh"
#include "simeng/memory/MMU.hh"
#include "simeng/pipeline/PipelineBuffer.hh"

namespace simeng {
namespace pipeline {

/** The various states of the loop buffer. */
enum class LoopBufferState {
  IDLE = 0,  // No operations
  WAITING,   // Waiting to find boundary instruction in fetch stream
  FILLING,   // Filling loop buffer with loop body
  SUPPLYING  // Feeding loop buffer content to output buffer
};

// Struct to hold information about a fetched instruction
struct loopBufferEntry {
  // Encoding of the instruction
  const uint32_t encoding;

  // Size of the instruction
  const uint16_t instructionSize;

  // PC of the instruction
  const uint64_t address;

  // Branch prediction made for instruction
  const BranchPrediction prediction;
};

/** A fetch and pre-decode unit for a pipelined processor. Responsible for
 * reading instruction memory and maintaining the program counter. */
class FetchUnit {
 public:
  /** Construct a fetch unit with a reference to an output buffer, the ISA, and
   * the current branch predictor, and information on the instruction memory. */
  FetchUnit(PipelineBuffer<MacroOp>& output, std::shared_ptr<memory::MMU> mmu,
            uint16_t blockSize, const arch::Architecture& isa,
            BranchPredictor& branchPredictor);

  /** Tick the fetch unit. Retrieves and pre-decodes the instruction at the
   * current program counter. */
  void tick();

  /** Function handle to retrieve branch that represents loop boundary. */
  void registerLoopBoundary(uint64_t branchAddress);

  /** Check whether the program has ended. Returns `true` if the current PC is
   * outside of instruction memory. */
  bool hasHalted() const;

  /** Get the current program counter. */
  uint64_t getPC() const { return pc_; }

  /** Update the program counter to the specified address. */
  void updatePC(uint64_t address);

  /** Request instructions at the current program counter for a future cycle. */
  void requestFromPC();

  /** Retrieve the number of cycles fetch terminated early due to a predicted
   * branch. */
  uint64_t getBranchStalls() const;

  /** Clear the loop buffer. */
  void flushLoopBuffer();

  /** Retrieve the number of branch instructions that have been fetched. */
  uint64_t getBranchFetchedCount() const;

  void setProgramByteLength(uint64_t length) { programByteLength_ = length; }

  /** Stop fetching: `tick` and `requestFromPC` do nothing until `unpause`.
   *  Used while the core drains for a context switch. */
  void pause();

  /** Resume fetching: `tick` and `requestFromPC` will fetch from memory. */
  void unpause() { paused_ = false; }

 private:
  enum class FetchFault {
    None,     // No fetch fault
    Pending,  // Block has returned empty, but earlier instructions must still
              // be output
    Sent  // Fault MacroOp has been output
  };

  /** The address of the next block to fetch, and the offset within it at
   * which useful data starts. */
  struct FetchBlock {
    uint64_t address;
    uint16_t offset;
  };

  /** Work out which block the fetch buffer needs next. */
  FetchBlock nextBlock() const;

  /** Append the next block to the fetch buffer if it has arrived, or record
   * a pending fault if it came back without data. */
  void refillFetchBuffer();

  /** Put a fetch-fault macro-op for the current PC into `slot`. */
  void emitFetchFault(MacroOp& slot);

  /** Supply macro-ops from the loop buffer to decode. */
  void supplyFromLoopBuffer();

  /** Update the loop buffer with the given instruction and prediction.
   *  Returns `true` if decoding should be stopped for this tick. */
  bool updateLoopBuffer(const std::shared_ptr<Instruction>& uop,
                        const BranchPrediction& prediction, uint16_t offset,
                        uint8_t bytesRead);

  /** Reference to the currently used ISA. */
  const arch::Architecture& isa_;

  /** The size of a fetch block, in bytes. */
  uint16_t blockSize_;

  /** A mask of the bits of the program counter to use for obtaining the block
   * address to fetch. */
  uint64_t blockMask_;

  /** The address of the block currently being requested from the MMU. */
  std::optional<uint64_t> requestedBlock_;

  /** The length of the available instruction memory. */
  uint64_t programByteLength_ = 0;

  /** The current program counter. */
  uint64_t pc_ = 0;

  /** The buffer used to hold fetched instruction data. */
  std::vector<uint8_t> fetchBuffer_;

  /** The amount of data currently in the fetch buffer. */
  uint16_t bufferedBytes_ = 0;

  /** The current fetch fault state. */
  FetchFault fetchFault_ = FetchFault::None;

  /** The current program halt state. Set to `true` when the PC leaves the
   * instruction memory region, and set back to `false` if the PC is returned to
   * the instruction region. */
  bool hasHalted_ = false;

  /** Whether the fetch unit is paused. */
  bool paused_ = false;

  /** An output buffer connecting this unit to the decode unit. */
  PipelineBuffer<MacroOp>& output_;

  /** An interface to the instruction memory. */
  std::shared_ptr<memory::MMU> mmu_;

  /** Reference to the current branch predictor. */
  BranchPredictor& branchPredictor_;

  /** A loop buffer to supply a detected loop instruction stream. */
  std::deque<loopBufferEntry> loopBuffer_;

  /** State of the loop buffer. */
  LoopBufferState loopBufferState_ = LoopBufferState::IDLE;

  /** The branch instruction that forms the loop. */
  uint64_t loopBoundaryAddress_ = 0;

  /** The number of cycles fetch terminated early due to a predicted branch. */
  uint64_t branchStalls_ = 0;

  /** The number of branch instructions that were fetched. */
  uint64_t branchesFetched_ = 0;

  /** Let the following PipelineFetchUnitTest derived classes be a friend of
   * this class to allow proper testing of 'tick' function. */
  friend class PipelineFetchUnitTest_invalidMinBytesAtEndOfBuffer_Test;
  friend class PipelineFetchUnitTest_minSizeInstructionAtEndOfBuffer_Test;
  friend class PipelineFetchUnitTest_validMinSizeReadsDontComplete_Test;
  friend class PipelineFetchUnitTest_invalidMinBytesreadsDontComplete_Test;
};

}  // namespace pipeline
}  // namespace simeng
