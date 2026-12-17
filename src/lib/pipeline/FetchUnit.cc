#include "simeng/pipeline/FetchUnit.hh"

#include <algorithm>

namespace simeng {
namespace pipeline {

FetchUnit::FetchUnit(PipelineBuffer<MacroOp>& output,
                     std::shared_ptr<memory::MMU> mmu, uint16_t blockSize,
                     const arch::Architecture& isa,
                     BranchPredictor& branchPredictor)
    : isa_(isa),
      blockSize_(blockSize),
      blockMask_(~(blockSize_ - 1)),
      output_(output),
      mmu_(mmu),
      branchPredictor_(branchPredictor) {
  assert(blockSize_ >= isa_.getMaxInstructionSize() &&
         "fetch block size must be larger than the largest instruction");
  fetchBuffer_ = std::vector<uint8_t>(2 * blockSize_);
}

void FetchUnit::tick() {
  if (output_.isStalled() || paused_ || hasHalted_ ||
      fetchFault_ == FetchFault::Sent) {
    return;
  }

  // If loop buffer has been filled, fill buffer to decode
  if (loopBufferState_ == LoopBufferState::SUPPLYING) {
    supplyFromLoopBuffer();
    return;
  }

  refillFetchBuffer();

  auto outputSlots = output_.getTailSlots();
  if (bufferedBytes_ < isa_.getMinInstructionSize()) {
    if (fetchFault_ == FetchFault::Pending) emitFetchFault(outputSlots[0]);
    return;
  }

  uint16_t offset = 0;
  for (size_t slot = 0; slot < output_.getWidth(); slot++) {
    auto& macroOp = outputSlots[slot];

    auto bytesRead = isa_.predecode(fetchBuffer_.data() + offset,
                                    bufferedBytes_, pc_, macroOp);

    // If predecode fails, either emit fetch fault or wait for data
    if (bytesRead == 0) {
      assert(bufferedBytes_ < isa_.getMaxInstructionSize() &&
             "unexpected predecode failure");
      if (fetchFault_ == FetchFault::Pending) emitFetchFault(outputSlots[slot]);
      break;
    }

    assert(bytesRead <= bufferedBytes_ &&
           "Predecode consumed more bytes than were available");

    // Create branch prediction after identifying instruction type
    // (e.g. RET, BL, etc).
    BranchPrediction prediction = {false, 0};
    if (macroOp[0]->isBranch()) {
      prediction = branchPredictor_.predict(pc_, macroOp[0]->getBranchType(),
                                            macroOp[0]->getKnownOffset());
      branchesFetched_++;
      macroOp[0]->setBranchPrediction(prediction);
    }

    if (updateLoopBuffer(macroOp[0], prediction, offset, bytesRead)) break;

    // Increment the offset, decrement available bytes
    offset += bytesRead;
    bufferedBytes_ -= bytesRead;

    pc_ = prediction.isTaken ? prediction.target : pc_ + bytesRead;

    if (pc_ >= programByteLength_) {
      hasHalted_ = true;
      break;
    }

    if (prediction.isTaken) {
      if (slot + 1 < output_.getWidth()) {
        branchStalls_++;
      }
      // Can't continue fetch immediately after a branch
      bufferedBytes_ = 0;
      fetchFault_ = FetchFault::None;
      break;
    }

    // Too few bytes remaining in buffer to continue
    if (bufferedBytes_ == 0) {
      break;
    }
  }

  if (bufferedBytes_ > 0) {
    // Move start of fetched data to beginning of fetch buffer
    std::memmove(fetchBuffer_.data(), fetchBuffer_.data() + offset,
                 bufferedBytes_);
  }

  mmu_->clearCompletedIntrReads();
}

void FetchUnit::registerLoopBoundary(uint64_t branchAddress) {
  // Set branch which forms the loop as the loopBoundaryAddress_ and place loop
  // buffer in state to begin filling once the loopBoundaryAddress_ has been
  // fetched
  loopBufferState_ = LoopBufferState::WAITING;
  loopBoundaryAddress_ = branchAddress;
}

bool FetchUnit::hasHalted() const { return hasHalted_; }

void FetchUnit::updatePC(uint64_t address) {
  pc_ = address;
  bufferedBytes_ = 0;
  fetchFault_ = FetchFault::None;
  hasHalted_ = (pc_ >= programByteLength_);
  mmu_->clearCompletedIntrReads();
  requestedBlock_ = std::nullopt;
}

void FetchUnit::requestFromPC() {
  // Do nothing if paused
  if (paused_) return;

  // Do nothing if supplying fetch stream from loop buffer
  if (loopBufferState_ == LoopBufferState::SUPPLYING) return;

  // Do nothing if buffer already contains enough data
  if (bufferedBytes_ >= isa_.getMaxInstructionSize()) return;

  // Do nothing if unit has halted to avoid invalid speculative memory reads
  // beyond the programByteLength_
  if (hasHalted_) return;

  // Do nothing if a fetch fault has been found
  if (fetchFault_ != FetchFault::None) return;

  FetchBlock block = nextBlock();

  // Do nothing if a block is already being requested
  if (requestedBlock_ == block.address) return;

  mmu_->requestInstrRead({block.address, blockSize_});
  requestedBlock_ = block.address;
}

uint64_t FetchUnit::getBranchStalls() const { return branchStalls_; }

void FetchUnit::flushLoopBuffer() {
  loopBuffer_.clear();
  loopBufferState_ = LoopBufferState::IDLE;
  loopBoundaryAddress_ = 0;
}

void FetchUnit::pause() {
  // The loop buffer doesn't advance pc_, so point it at the next instruction
  // the loop buffer would have supplied before clearing it
  if (loopBufferState_ == LoopBufferState::SUPPLYING) {
    updatePC(loopBuffer_.front().address);
  }
  flushLoopBuffer();
  paused_ = true;
}

uint64_t FetchUnit::getBranchFetchedCount() const { return branchesFetched_; }

FetchUnit::FetchBlock FetchUnit::nextBlock() const {
  if (bufferedBytes_ > 0) {
    // Buffer holds the tail of the previous block; the next block is aligned
    uint64_t address = pc_ + bufferedBytes_;
    assert((address & ~blockMask_) == 0 && "misaligned fetch buffer");
    return {address, 0};
  }
  // Buffer is empty: start from the PC, part-way into its block
  uint64_t address = pc_ & blockMask_;
  return {address, static_cast<uint16_t>(pc_ - address)};
}

void FetchUnit::refillFetchBuffer() {
  if (bufferedBytes_ >= isa_.getMaxInstructionSize()) return;  // enough already
  if (fetchFault_ != FetchFault::None) return;  // nothing more to fetch

  auto block = nextBlock();
  const auto& fetched = mmu_->getCompletedInstrReads();
  auto it = std::find_if(fetched.begin(), fetched.end(), [&](const auto& r) {
    return r.target.vaddr == block.address;
  });

  if (it == fetched.end()) return;  // not arrived yet

  requestedBlock_ = std::nullopt;

  if (!it->data) {                  // faulted
    fetchFault_ = FetchFault::Pending;
    return;
  }

  std::memcpy(fetchBuffer_.data() + bufferedBytes_,
              it->data.getAsVector<uint8_t>() + block.offset,
              blockSize_ - block.offset);
  bufferedBytes_ += blockSize_ - block.offset;
}

void FetchUnit::emitFetchFault(MacroOp& slot) {
  isa_.createFetchFaultMacroOp(pc_, slot);
  fetchFault_ = FetchFault::Sent;
  bufferedBytes_ = 0;
}

void FetchUnit::supplyFromLoopBuffer() {
  auto outputSlots = output_.getTailSlots();
  for (size_t slot = 0; slot < output_.getWidth(); slot++) {
    auto& macroOp = outputSlots[slot];
    auto bytesRead = isa_.predecode(
        reinterpret_cast<const uint8_t*>(&(loopBuffer_.front().encoding)),
        loopBuffer_.front().instructionSize, loopBuffer_.front().address,
        macroOp);

    if (bytesRead == 0) {
      std::cerr << "[SimEng:FetchUnit] Predecode returned 0 bytes while loop "
                   "buffer supplying"
                << std::endl;
      exit(1);
    }

    // Set prediction to recorded value during loop buffer filling
    if (macroOp[0]->isBranch()) {
      macroOp[0]->setBranchPrediction(loopBuffer_.front().prediction);
      // Calling predict() in order to log the branch in the branch
      // predictor. The branch needs to be logged in the branch predictor
      // so that the branch predictor has the information needed to update
      // itself when the branch instruction is retired. However, we are
      // reusing the prediction from the loop buffer, thus we do not
      // use the return value from predict().
      branchPredictor_.predict(macroOp[0]->getInstructionAddress(),
                               macroOp[0]->getBranchType(),
                               macroOp[0]->getKnownOffset());
      branchesFetched_++;
    }

    // Cycle queue by moving front entry to back
    loopBuffer_.push_back(loopBuffer_.front());
    loopBuffer_.pop_front();
  }
}

bool FetchUnit::updateLoopBuffer(const std::shared_ptr<Instruction>& uop,
                                 const BranchPrediction& prediction,
                                 uint16_t offset, uint8_t bytesRead) {
  if (loopBufferState_ == LoopBufferState::FILLING) {
    // Record this instruction as part of the loop body
    uint32_t encoding;
    std::memcpy(&encoding, fetchBuffer_.data() + offset, sizeof(uint32_t));
    loopBuffer_.push_back({encoding, bytesRead, pc_, prediction});
  } else if (loopBufferState_ != LoopBufferState::WAITING) {
    return false;  // IDLE: nothing to track
  }

  if (pc_ != loopBoundaryAddress_) return false;

  // At the boundary: a not-taken branch here leaves the loop
  if (uop->isBranch() && !prediction.isTaken) {
    loopBufferState_ = LoopBufferState::IDLE;
    return false;
  }

  if (loopBufferState_ == LoopBufferState::WAITING) {
    // Loop is being re-entered: start recording its body
    loopBufferState_ = LoopBufferState::FILLING;
    return false;
  }

  // FILLING and the whole body is recorded: supply from the loop buffer
  loopBufferState_ = LoopBufferState::SUPPLYING;
  bufferedBytes_ = 0;
  return true;
}

}  // namespace pipeline
}  // namespace simeng
