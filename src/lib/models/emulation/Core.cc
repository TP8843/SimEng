#include "simeng/models/emulation/Core.hh"

#include <cstring>
#include <iostream>

#include "simeng/Core.hh"
#include "simeng/memory/MemRequests.hh"

namespace simeng {
namespace models {
namespace emulation {


Core::Core(arch::Architecture& isa, std::shared_ptr<memory::MMU> mmu,
           arch::sendSyscallToHandler handleSyscall,
           std::function<void(OS::cpuContext, uint16_t, CoreStatus, uint64_t)>
               updateCoreDescInOS)
    : mmu_(mmu),
      isa_(isa),
      registerFileSet_(config::SimInfo::getArchRegStruct()),
      architecturalRegisterFileSet_(registerFileSet_),
      handleSyscall_(handleSyscall),
      updateCoreDescInOS_(updateCoreDescInOS) {
  // Get cache line width from config
  cacheLineWidth_ = config::SimInfo::getValue<uint64_t>(
      config::SimInfo::getConfig()["Memory-Hierarchy"]["Cache-Line-Width"]);
        
  // Create exception handler based on chosen architecture
  exceptionHandlerFactory(config::SimInfo::getISA());
}

void Core::tick() {
  ticks_++;
  // std::cerr << "==== " << ticks_ << " === " << pc_ << " ====" << std::endl;
  isa_.updateSystemTimerRegisters(&registerFileSet_, ticks_);

  if (subInsns_ > 10000000000) {
    std::cout << "[SimEng:Core" << coreId_ << ":TID" << currentTID_
              << "] Instructions retired so far: "
              << FormatWithCommas<uint64_t>(instructionsExecuted_) << std::endl;
    subInsns_ = 0;
  }

  switch (status_) {
    case CoreStatus::idle:
      idle_ticks_++;
      return;
    case CoreStatus::switching:
      // Ensure there are no instructions left to execute,
      // no pending reads/writes,
      // and there's no active exception before context switching.
      if (microOps_.empty() && (exceptionGenerated_ == false) && 
          pendingReads_ == 0 &&
          readRequestPending_ == false &&
          writeRequestPending_ == false) {
        macroOp_.clear();
        pendingReads_ = 0;
        previousAddresses_.clear();
        status_ = CoreStatus::idle;
        updateCoreDescInOS_(getCurrentContext(), getCoreId(), CoreStatus::idle,
                            0);
        return;
      }
      break;
    case CoreStatus::halted:
      return;
    default:
      break;
  }

  // Increase tick count for current process execution
  procTicks_++;

  if (pc_ >= programByteLength_) {
    status_ = CoreStatus::idle;
    std::exit(1);
    return;
  }

  if (exceptionGenerated_) {
    processException();
    return;
  }

  if (inFlightStoreCondReqs_ > 0) {
    auto& uop = microOps_.front();
    assert(uop->isStoreCond());

    // If conditional store has completed, do writeback
    if (uop->isCondResultReady()) {
      inFlightStoreCondReqs_ = 0;
      auto results = uop->getResults();
      auto destinations = uop->getDestinationRegisters();
      for (size_t i = 0; i < results.size(); i++) {
        auto reg = destinations[i];

        // if (currentTID_ == 1) {
        // outputFile_ << "\t{" << unsigned(destinations[i].type) << ":"
        //             << destinations[i].tag << "}"
        //             << " <- " << std::hex;
        // for (int j = results[i].size() - 1; j >= 0; j--) {
        //   if (unsigned(results[i].getAsVector<uint8_t>()[j]) < 16)
        //     outputFile_ << "0";

        //   outputFile_ << unsigned(results[i].getAsVector<uint8_t>()[j]);
        // }
        // outputFile_ << std::dec << std::endl;
        // }
        registerFileSet_.set(reg, results[i]);
      }
      instructionsExecuted_++;
      subInsns_++;
      microOps_.pop();
    }
    return;
  }

  if (readRequestPending_) {
    auto& uop = microOps_.front();
    if (issueRead(uop)) {
      readRequestPending_ = false;
      pendingReads_ = uop->getGeneratedAddresses().size();
    }

    return;
  }

  if (writeRequestPending_) {
    auto& uop = microOps_.front();
    if (issueWrite(uop)) {
      writeRequestPending_ = false;
      completeStore(uop);
    }

    return;
  }

  if (pendingReads_ > 0) {
    // Handle pending reads to a uop
    auto& uop = microOps_.front();
    if (uop->hasAllData()) {
      pendingReads_ = 0;
      // Load complete: resume execution
      execute(uop);
    }
    // More data pending, end cycle early
    return;
  }

  // Determine if new uops are needed to be fetched
  if (microOps_.empty() && (status_ != CoreStatus::switching)) {
    // Fetch: decode from the fetch buffer, refilling it a cache line at a
    // time
    if (!fetchInstructionBytes()) return;

    auto bytesRead = isa_.predecode(fetchBuf_.data() + (pc_ - fetchBufBase_),
                                    FETCH_SIZE, pc_, macroOp_);
    pc_ += bytesRead;

    // Decode
    for (size_t index = 0; index < macroOp_.size(); index++) {
      microOps_.push(std::move(macroOp_[index]));
    }
  }

  auto& uop = microOps_.front();

  if (uop->exceptionEncountered()) {
    handleException(uop);
    return;
  }

  // Issue
  auto registers = uop->getSourceRegisters();
  for (size_t i = 0; i < registers.size(); i++) {
    auto reg = registers[i];
    if (!uop->isOperandReady(i)) {
      uop->supplyOperand(i, registerFileSet_.get(reg));
    }
  }

  // Execute
  if (uop->isLoad()) {
    auto addresses = uop->generateAddresses();
    previousAddresses_.clear();
    if (uop->exceptionEncountered()) {
      handleException(uop);
      return;
    }
    if (addresses.size() > 0) {
      // Memory reads are required; request them, set `pendingReads_`
      // accordingly, and end the cycle early

      // Store addresses for use by next store data operation
      previousAddresses_.assign(addresses.begin(), addresses.end());

      // If read request can be issued, do so; otherwise, mark as pending
      if (issueRead(uop)) {
        pendingReads_ = addresses.size();
      } else {
        readRequestPending_ = true;
      }
      
      return;
    } else {
      // Early execution due to lacking addresses
      execute(uop);
      return;
    }
  } else if (uop->isStoreAddress()) {
    auto addresses = uop->generateAddresses();
    previousAddresses_.clear();
    if (uop->exceptionEncountered()) {
      handleException(uop);
      return;
    }
    // Store addresses for use by next store data operation
    for (auto const& target : addresses) {
      previousAddresses_.push_back(target);
    }
    if (uop->isStoreData()) {
      execute(uop);
    } else {
      microOps_.pop();
    }

    return;
  }

  execute(uop);
}

void Core::execute(std::shared_ptr<Instruction>& uop) {
  uop->execute();

  if (uop->exceptionEncountered()) {
    handleException(uop);
    return;
  }

  if (uop->isStoreData()) {
    auto data = uop->getData();
    if (data.size() != 0) {
      assert(data.size() == previousAddresses_.size() &&
          "[SimEng:Core] Store data count does not match generated addresses");

      // Set memory addresses for the write request
      uop->setMemoryAddresses(previousAddresses_);

      // A store into buffered instruction bytes (self-modifying code) makes
      // them stale
      for (const auto& target : previousAddresses_) {
        if (overlapsFetchBuffer(target.vaddr, target.size)) {
          invalidateFetchBuffer();
          break;
        }
      }

      if (!issueWrite(uop)) {
        writeRequestPending_ = true;
        return; // Retried next tick
      }

      return completeStore(uop);
    }
  } else if (uop->isBranch()) {
    pc_ = uop->getBranchAddress();
    branchesExecuted_++;
  }

  // Writeback
  writeback(uop);
}

bool Core::fetchInstructionBytes() {
  uint64_t bufEnd = fetchBufBase_ + fetchBuf_.size();
  if (pc_ >= fetchBufBase_ && pc_ + FETCH_SIZE <= bufEnd) return true;

  // If pc_ is in the buffer but its instruction may run past the end (a
  // cache line boundary), append the next line; otherwise start afresh from
  // the line holding pc_
  bool append = !fetchBuf_.empty() && pc_ >= fetchBufBase_ && pc_ < bufEnd;
  uint64_t line = append ? bufEnd : pc_ - (pc_ % cacheLineWidth_);

  if (fetchPending_ != line) {
    mmu_->clearCompletedIntrReads();
    mmu_->requestInstrRead({line, static_cast<uint32_t>(cacheLineWidth_)});
    fetchPending_ = line;
  }

  for (const auto& read : mmu_->getCompletedInstrReads()) {
    if (read.target.vaddr != line) continue;
    if (read.data.size() == 0) {
      // A faulting or ignored read returns no data
      std::cerr << "[SimEng:Core] Instruction fetch abort at 0x" << std::hex
                << line << " (pc 0x" << pc_ << ")" << std::dec << std::endl;
      std::exit(1);
    }
    if (append) {
      // Keep only the bytes from pc_ onwards, so the buffer stays small
      fetchBuf_.erase(fetchBuf_.begin(),
                      fetchBuf_.begin() + (pc_ - fetchBufBase_));
      fetchBufBase_ = pc_;
    } else {
      fetchBuf_.clear();
      fetchBufBase_ = line;
    }
    const uint8_t* bytes = read.data.getAsVector<uint8_t>();
    fetchBuf_.insert(fetchBuf_.end(), bytes, bytes + read.data.size());
    fetchPending_ = NO_FETCH;
    mmu_->clearCompletedIntrReads();
    break;
  }

  bufEnd = fetchBufBase_ + fetchBuf_.size();
  return pc_ >= fetchBufBase_ && pc_ + FETCH_SIZE <= bufEnd;
}

void Core::handleException(const std::shared_ptr<Instruction>& instruction) {
  exceptionGenerated_ = true;
  exceptionHandler_->registerException(instruction);
  processException();
}

void Core::processException() {
  assert(exceptionGenerated_ != false &&
         "[SimEng:Core] Attempted to process an exception handler that wasn't "
         "active");
  if (mmu_->hasPendingRequests()) {
    // Must wait for all memory requests to complete before processing the
    // exception
    return;
  }

  bool success = exceptionHandler_->tick();
  if (!success) {
    // Handler needs further ticks to complete
    return;
  }

  const auto& result = exceptionHandler_->getResult();

  if (result.fatal) {
    pc_ = programByteLength_;
    status_ = CoreStatus::halted;
    updateCoreDescInOS_(getCurrentContext(), getCoreId(), CoreStatus::halted,
                        0);
    std::cout << "[SimEng:Core] Halting due to fatal exception" << std::endl;
  } else {
    pc_ = result.instructionAddress;

    // Syscalls may have changed memory or mappings (write to code, mmap,
    // munmap, mprotect), so restart fetching
    invalidateFetchBuffer();

    applyStateChange(result.stateChange);
    if (result.idleAfterSyscall) {
      status_ = CoreStatus::idle;
      contextSwitches_++;
      updateCoreDescInOS_(getCurrentContext(true), getCoreId(),
                          CoreStatus::idle, 0);
    }
  }

  exceptionGenerated_ = false;

  microOps_.pop();
}

bool Core::issueRead(const std::shared_ptr<Instruction>& uop) {
  if (uop->getPendingTranslation() == memory::pendingState::WAITING)
    return false;
  return mmu_->requestRead(uop) == memory::requestSuccess::SUCCESS;
}

bool Core::issueWrite(const std::shared_ptr<Instruction>& uop) {
  if (uop->getPendingTranslation() == memory::pendingState::WAITING)
    return false;
  return mmu_->requestWrite(uop, uop->getData()) == memory::requestSuccess::SUCCESS;
}

void Core::completeStore(std::shared_ptr<Instruction>& uop) {
  if (uop->isStoreCond()) {
    inFlightStoreCondReqs_ = previousAddresses_.size();
    return;
  }

  writeback(uop);
}

void Core::writeback(std::shared_ptr<Instruction>& uop) {
  auto results = uop->getResults();
  auto destinations = uop->getDestinationRegisters();

  for (size_t i = 0; i < results.size(); i++) {
    auto reg = destinations[i];
    registerFileSet_.set(reg, results[i]);
  }

  if (uop->isLastMicroOp()) {
    instructionsExecuted_++;
    subInsns_++;
  }

  microOps_.pop();
}

void Core::applyStateChange(const OS::ProcessStateChange& change) {
  // Update registers in accoradance with the ProcessStateChange type
  switch (change.type) {
    case OS::ChangeType::INCREMENT: {
      for (size_t i = 0; i < change.modifiedRegisters.size(); i++) {
        registerFileSet_.set(
            change.modifiedRegisters[i],
            registerFileSet_.get(change.modifiedRegisters[i]).get<uint64_t>() +
                change.modifiedRegisterValues[i].get<uint64_t>());
      }
      break;
    }
    case OS::ChangeType::DECREMENT: {
      for (size_t i = 0; i < change.modifiedRegisters.size(); i++) {
        registerFileSet_.set(
            change.modifiedRegisters[i],
            registerFileSet_.get(change.modifiedRegisters[i]).get<uint64_t>() -
                change.modifiedRegisterValues[i].get<uint64_t>());
      }
      break;
    }
    default: {  // OS::ChangeType::REPLACEMENT
      // If type is ChangeType::REPLACEMENT, set new values
      for (size_t i = 0; i < change.modifiedRegisters.size(); i++) {
        registerFileSet_.set(change.modifiedRegisters[i],
                             change.modifiedRegisterValues[i]);
      }
      break;
    }
  }

  // Update memory
  // TODO: Analyse if ChangeType::INCREMENT or ChangeType::DECREMENT case is
  // required for memory changes
  for (size_t i = 0; i < change.memoryAddresses.size(); i++) {
    if (overlapsFetchBuffer(change.memoryAddresses[i].vaddr,
                            change.memoryAddresses[i].size))
      invalidateFetchBuffer();
    mmu_->requestWrite(change.memoryAddresses[i],
                       change.memoryAddressValues[i]);
  }

}

CoreStatus Core::getStatus() { return status_; }

void Core::setStatus(CoreStatus newStatus) { status_ = newStatus; }

uint64_t Core::getCurrentTID() const { return currentTID_; }

uint16_t Core::getCoreId() const { return coreId_; }

void Core::setCoreId(uint16_t id) { coreId_ = id; }

const ArchitecturalRegisterFileSet& Core::getArchitecturalRegisterFileSet()
    const {
  return architecturalRegisterFileSet_;
}

void Core::sendSyscall(OS::SyscallInfo syscallInfo) const {
  handleSyscall_(syscallInfo);
}

void Core::receiveSyscallResult(const OS::SyscallResult result) const {
  exceptionHandler_->processSyscallResult(result);
}

uint64_t Core::getInstructionsRetiredCount() const {
  return instructionsExecuted_;
}

std::map<std::string, std::string> Core::getStats() const {
  return {{"cycles", FormatWithCommas<uint64_t>(ticks_)},
          {"retired", FormatWithCommas<uint64_t>(instructionsExecuted_)},
          {"branch.executed", FormatWithCommas<uint64_t>(branchesExecuted_)},
          {"idle.ticks", FormatWithCommas<uint64_t>(idle_ticks_)},
          {"context.switches", FormatWithCommas<uint64_t>(contextSwitches_)}};
}

void Core::schedule(simeng::OS::cpuContext newContext) {
  currentTID_ = newContext.TID;
  programByteLength_ = newContext.progByteLen;
  pc_ = newContext.pc;
  for (size_t type = 0; type < newContext.regFile.size(); type++) {
    for (size_t tag = 0; tag < newContext.regFile[type].size(); tag++) {
      registerFileSet_.set({(uint8_t)type, (uint16_t)tag},
                           newContext.regFile[type][tag]);
    }
  }
  status_ = CoreStatus::executing;
  procTicks_ = 0;
  isa_.updateAfterContextSwitch(newContext);
  mmu_->setTid(currentTID_);

  // A different thread may have a different address space; the first tick
  // fetches from the new pc_
  mmu_->clearCompletedIntrReads();
  invalidateFetchBuffer();
}

bool Core::interrupt() {
  if (exceptionGenerated_ == false) {
    status_ = CoreStatus::switching;
    contextSwitches_++;
    return true;
  }
  return false;
}

uint64_t Core::getCurrentProcTicks() const { return procTicks_; }

simeng::OS::cpuContext Core::getCurrentContext(bool clearTID) {
  OS::cpuContext newContext;
  newContext.TID = currentTID_;
  newContext.pc = pc_;
  // progByteLen will not change in process so do not need to set it
  // Don't need to explicitly save SP as will be in reg file contents
  auto regFileStruc = config::SimInfo::getArchRegStruct();
  newContext.regFile.resize(regFileStruc.size());
  for (size_t i = 0; i < regFileStruc.size(); i++) {
    newContext.regFile[i].resize(regFileStruc[i].quantity);
  }
  // Set all reg Values
  for (size_t type = 0; type < newContext.regFile.size(); type++) {
    for (size_t tag = 0; tag < newContext.regFile[type].size(); tag++) {
      newContext.regFile[type][tag] =
          registerFileSet_.get({(uint8_t)type, (uint16_t)tag});
    }
  }
  if (clearTID) currentTID_ = -1;
  // Do not need to explicitly set newContext.sp as it will be included in
  // regFile
  return newContext;
}

}  // namespace emulation
}  // namespace models
}  // namespace simeng
