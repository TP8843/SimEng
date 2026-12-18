#include "simeng/models/outoforder/Core.hh"

#include <algorithm>
#include <cstdint>
#include <iomanip>
#include <ios>
#include <sstream>
#include <string>

#include "simeng/Core.hh"
#include "simeng/pipeline/DecodeUnit.hh"
#include "simeng/pipeline/DispatchIssueUnit.hh"
#include "simeng/pipeline/FetchUnit.hh"
#include "simeng/pipeline/LoadStoreQueue.hh"
#include "simeng/pipeline/RenameUnit.hh"
#include "simeng/pipeline/ReorderBuffer.hh"

namespace simeng {
namespace models {
namespace outoforder {

Core::Core(arch::Architecture& isa, BranchPredictor& branchPredictor,
           std::shared_ptr<memory::MMU> mmu,
           pipeline::PortAllocator& portAllocator,
           arch::sendSyscallToHandler handleSyscall,
           std::function<void(OS::cpuContext, uint16_t, CoreStatus, uint64_t)>
               updateCoreDescInOS,
           ryml::ConstNodeRef config)
    : isa_(isa),
      mmu_(mmu),
      physicalRegisterStructures_(config::SimInfo::getPhysRegStruct()),
      physicalRegisterQuantities_(config::SimInfo::getPhysRegQuantities()),
      registerFileSet_(physicalRegisterStructures_),
      registerAliasTable_(config::SimInfo::getArchRegStruct(),
                          physicalRegisterQuantities_),
      mappedRegisterFileSet_(registerFileSet_, registerAliasTable_),
      fetchToDecodeBuffer_(config["Pipeline-Widths"]["FrontEnd"].as<uint16_t>(),
                           {}),
      decodeToRenameBuffer_(
          config["Pipeline-Widths"]["FrontEnd"].as<uint16_t>(), nullptr),
      renameToDispatchBuffer_(
          config["Pipeline-Widths"]["FrontEnd"].as<uint16_t>(), nullptr),
      issuePorts_(config["Execution-Units"].num_children(), {1, nullptr}),
      completionSlots_(
          config["Execution-Units"].num_children() +
              config["Pipeline-Widths"]["LSQ-Completion"].as<uint16_t>(),
          {1, nullptr}),
      fetchUnit_(fetchToDecodeBuffer_, mmu_,
                 config["Fetch"]["Fetch-Block-Size"].as<uint16_t>(), isa,
                 branchPredictor),
      decodeUnit_(fetchToDecodeBuffer_, decodeToRenameBuffer_, branchPredictor),
      renameUnit_(decodeToRenameBuffer_, renameToDispatchBuffer_,
                  reorderBuffer_, registerAliasTable_, loadStoreQueue_,
                  physicalRegisterStructures_.size()),
      dispatchIssueUnit_(renameToDispatchBuffer_, issuePorts_, registerFileSet_,
                         portAllocator, physicalRegisterQuantities_),
      writebackUnit_(
          completionSlots_, registerFileSet_,
          [this](auto insnId) { reorderBuffer_.commitMicroOps(insnId); }),
      reorderBuffer_(
          config["Queue-Sizes"]["ROB"].as<uint32_t>(), registerAliasTable_,
          loadStoreQueue_,
          [this](auto instruction) { raiseException(instruction); },
          [this](auto branchAddress) {
            fetchUnit_.registerLoopBoundary(branchAddress);
          },
          branchPredictor, config["Fetch"]["Loop-Buffer-Size"].as<uint16_t>(),
          config["Fetch"]["Loop-Detection-Threshold"].as<uint16_t>()),
      loadStoreQueue_(
          config["Queue-Sizes"]["Load"].as<uint32_t>(),
          config["Queue-Sizes"]["Store"].as<uint32_t>(), mmu_,
          {completionSlots_.data() + config["Execution-Units"].num_children(),
           config["Pipeline-Widths"]["LSQ-Completion"].as<uint16_t>()},
          [this](auto regs, auto values) {
            dispatchIssueUnit_.forwardOperands(regs, values);
          },
          [](auto uop) { uop->setCommitReady(); }),
      portAllocator_(portAllocator),
      commitWidth_(config["Pipeline-Widths"]["Commit"].as<uint16_t>()),
      branchPredictor_(branchPredictor),
      handleSyscall_(handleSyscall),
      updateCoreDescInOS_(updateCoreDescInOS) {
  for (size_t i = 0; i < config["Execution-Units"].num_children(); i++) {
    // Create vector of blocking groups
    std::vector<uint16_t> blockingGroups = {};
    for (ryml::ConstNodeRef grp :
         config["Execution-Units"][i]["Blocking-Group-Nums"]) {
      blockingGroups.push_back(grp.as<uint16_t>());
    }
    executionUnits_.emplace_back(
        issuePorts_[i], completionSlots_[i],
        [this](auto regs, auto values) {
          dispatchIssueUnit_.forwardOperands(regs, values);
        },
        [this](auto uop) { loadStoreQueue_.startLoad(uop); },
        [this](auto uop) { loadStoreQueue_.supplyStoreData(uop); },
        [](auto uop) { uop->setCommitReady(); },
        config["Execution-Units"][i]["Pipelined"].as<bool>(), blockingGroups);
  }
  // Provide reservation size getter to A64FX port allocator
  portAllocator.setRSSizeGetter([this](std::vector<uint32_t>& sizeVec) {
    dispatchIssueUnit_.getRSSizes(sizeVec);
  });

  exceptionHandlerFactory(config::SimInfo::getISA());
}

void Core::tick() {
  ticks_++;
  isa_.updateSystemTimerRegisters(&registerFileSet_, ticks_);

  switch(status_) {
    case CoreStatus::idle:
      idle_ticks_++;
      return;
    case CoreStatus::halted:
      return;
    case CoreStatus::switching:
      // Fetch is paused; switch out once everything in flight has finished
      if (isDrained()) {
        status_ = CoreStatus::idle;
        updateCoreDescInOS_(getCurrentContext(true), getCoreId(),
                            CoreStatus::idle, 0);
        return;
      }
      break;
    case CoreStatus::executing:
      break;
  }

  if (exceptionGenerated_) {
    processException();
    return;
  }

  procTicks_++;

  // Tick port allocators internal functionality at start of cycle
  portAllocator_.tick();

  // Writeback must be ticked at start of cycle, to ensure decode reads the
  // correct values
  writebackUnit_.tick();

  // Tick units
  fetchUnit_.tick();
  decodeUnit_.tick();
  renameUnit_.tick();
  dispatchIssueUnit_.tick();
  for (auto& eu : executionUnits_) {
    // Tick each execution unit
    eu.tick();
  }

  loadStoreQueue_.tick();

  // Late tick for the dispatch/issue unit to issue newly ready uops
  dispatchIssueUnit_.issue();

  // Tick buffers
  // Each unit must have wiped the entries at the head of the buffer after use,
  // as these will now loop around and become the tail.
  fetchToDecodeBuffer_.tick();
  decodeToRenameBuffer_.tick();
  renameToDispatchBuffer_.tick();
  for (auto& issuePort : issuePorts_) {
    issuePort.tick();
  }
  for (auto& completionSlot : completionSlots_) {
    completionSlot.tick();
  }

  // Commit instructions from ROB
  reorderBuffer_.commit(commitWidth_);

  if (exceptionGenerated_) {
    // Fetch restarts from the handler's resume address
    handleException();
    return;
  }

  flushIfNeeded();
  fetchUnit_.requestFromPC();
}

bool Core::isDrained() const {
  return fetchToDecodeBuffer_.isEmpty() && decodeToRenameBuffer_.isEmpty() &&
         renameToDispatchBuffer_.isEmpty() && reorderBuffer_.size() == 0 &&
         !loadStoreQueue_.hasPendingWrites() && !mmu_->hasPendingRequests() &&
         !exceptionGenerated_;
}

const ArchitecturalRegisterFileSet& Core::getArchitecturalRegisterFileSet()
    const {
  return mappedRegisterFileSet_;
}

uint64_t Core::getInstructionsRetiredCount() const {
  return reorderBuffer_.getInstructionsCommittedCount();
}

std::map<std::string, std::string> Core::getStats() const {
  auto retired = reorderBuffer_.getInstructionsCommittedCount();
  auto ipc = retired / static_cast<float>(ticks_);
  std::ostringstream ipcStr;
  ipcStr << std::setprecision(2) << ipc;

  auto branchStalls = fetchUnit_.getBranchStalls();

  auto earlyFlushes = decodeUnit_.getEarlyFlushes();

  auto allocationStalls = renameUnit_.getAllocationStalls();
  auto robStalls = renameUnit_.getROBStalls();
  auto lqStalls = renameUnit_.getLoadQueueStalls();
  auto sqStalls = renameUnit_.getStoreQueueStalls();

  auto rsStalls = dispatchIssueUnit_.getRSStalls();
  auto frontendStalls = dispatchIssueUnit_.getFrontendStalls();
  auto backendStalls = dispatchIssueUnit_.getBackendStalls();
  auto portBusyStalls = dispatchIssueUnit_.getPortBusyStalls();

  uint64_t totalBranchesFetched = fetchUnit_.getBranchFetchedCount();
  uint64_t totalBranchesRetired = reorderBuffer_.getRetiredBranchesCount();
  uint64_t totalBranchMispredicts = reorderBuffer_.getBranchMispredictedCount();

  auto branchMissRate = 100.0 * static_cast<double>(totalBranchMispredicts) /
                        static_cast<double>(totalBranchesRetired);
  std::ostringstream branchMissRateStr;
  branchMissRateStr << std::setprecision(3) << branchMissRate << "%";

  return {{"cycles", std::to_string(ticks_)},
          {"retired", std::to_string(retired)},
          {"ipc", ipcStr.str()},
          {"flushes", std::to_string(flushes_)},
          {"fetch.branchStalls", std::to_string(branchStalls)},
          {"decode.earlyFlushes", std::to_string(earlyFlushes)},
          {"rename.allocationStalls", std::to_string(allocationStalls)},
          {"rename.robStalls", std::to_string(robStalls)},
          {"rename.lqStalls", std::to_string(lqStalls)},
          {"rename.sqStalls", std::to_string(sqStalls)},
          {"dispatch.rsStalls", std::to_string(rsStalls)},
          {"issue.frontendStalls", std::to_string(frontendStalls)},
          {"issue.backendStalls", std::to_string(backendStalls)},
          {"issue.portBusyStalls", std::to_string(portBusyStalls)},
          {"branch.fetched", std::to_string(totalBranchesFetched)},
          {"branch.retired", std::to_string(totalBranchesRetired)},
          {"branch.mispredicted", std::to_string(totalBranchMispredicts)},
          {"branch.missrate", branchMissRateStr.str()},
          {"lsq.loadViolations",
           std::to_string(reorderBuffer_.getViolatingLoadsCount())},
          {"idle.ticks", std::to_string(idle_ticks_)},
          {"context.switches", std::to_string(contextSwitches_)}};
}

void Core::raiseException(const std::shared_ptr<Instruction>& instruction) {
  exceptionGenerated_ = true;
  exceptionGeneratingInstruction_ = instruction;
}

void Core::handleException() {
  // Check for branch instructions in buffer, and flush them from the BP.
  // Then empty the buffers
  branchPredictor_.flushBranchesInBufferFromSelf(fetchToDecodeBuffer_);
  fetchToDecodeBuffer_.fill({});
  fetchToDecodeBuffer_.stall(false);

  branchPredictor_.flushBranchesInBufferFromSelf(decodeToRenameBuffer_);
  decodeToRenameBuffer_.fill(nullptr);
  decodeToRenameBuffer_.stall(false);

  // Instructions in this buffer are already accounted for in the ROB so no
  // need to check for branch instructions in this buffer
  renameToDispatchBuffer_.fill(nullptr);
  renameToDispatchBuffer_.stall(false);

  // Flush everything younger than the exception-generating instruction.
  // This must happen prior to handling the exception to ensure the commit state
  // is up-to-date with the register mapping table
  reorderBuffer_.flush(exceptionGeneratingInstruction_->getInstructionId());
  fetchUnit_.flushLoopBuffer();
  decodeUnit_.purgeFlushed();
  dispatchIssueUnit_.purgeFlushed();
  loadStoreQueue_.purgeFlushed();
  for (auto& eu : executionUnits_) {
    eu.purgeFlushed();
  }

  exceptionHandler_->registerException(exceptionGeneratingInstruction_);
  processException();
}

void Core::processException() {
  assert(exceptionGenerated_ &&
         "[SimEng:Core] Attempted to process an exception that wasn't raised");

  // Stores committed before the exception must reach memory before the
  // handler runs (a syscall may read them). Only the LSQ's pending writes are
  // left after the flush, so ticking it just sends those.
  if (loadStoreQueue_.hasPendingWrites()) {
    loadStoreQueue_.tick();
    return;
  }
  if (mmu_->hasPendingRequests()) {
    // Must wait for all memory requests to complete before processing the
    // exception
    return;
  }

  bool success = exceptionHandler_->tick();
  if (!success) {
    // Exception handler requires further ticks to complete
    return;
  }

  const auto& result = exceptionHandler_->getResult();

  if (result.fatal) {
    status_ = CoreStatus::halted;
    updateCoreDescInOS_(getCurrentContext(), getCoreId(), CoreStatus::halted, 0);
    std::cout << "[SimEng:Core] Halting due to fatal exception" << std::endl;
  } else {
    // Set the PC before any getCurrentContext call, which reads it
    fetchUnit_.updatePC(result.instructionAddress);
    applyStateChange(result.stateChange);
    if (result.idleAfterSyscall) {
      status_ = CoreStatus::idle;
      contextSwitches_++;
      updateCoreDescInOS_(getCurrentContext(true), getCoreId(),
                          CoreStatus::idle, 0);
    }
  }

  exceptionGenerated_ = false;
  exceptionGeneratingInstruction_ = nullptr;
}

void Core::applyStateChange(const OS::ProcessStateChange& change) {
  // Update registers in accordance with the ProcessStateChange type.
  switch (change.type) {
    case OS::ChangeType::INCREMENT:
      for (size_t i = 0; i < change.modifiedRegisters.size(); i++) {
        mappedRegisterFileSet_.set(
          change.modifiedRegisters[i],
          mappedRegisterFileSet_.get(change.modifiedRegisters[i])
              .get<uint64_t>() +
            change.modifiedRegisterValues[i].get<uint64_t>()
        );
      }
      break;
    case OS::ChangeType::DECREMENT:
      for (size_t i = 0; i < change.modifiedRegisters.size(); i++) {
        mappedRegisterFileSet_.set(
          change.modifiedRegisters[i],
          mappedRegisterFileSet_.get(change.modifiedRegisters[i])
              .get<uint64_t>() -
            change.modifiedRegisterValues[i].get<uint64_t>()
        );
      }
      break;
    default: // Replacement
      for (size_t i = 0; i < change.modifiedRegisters.size(); i++) {
        mappedRegisterFileSet_.set(change.modifiedRegisters[i],
                                   change.modifiedRegisterValues[i]);
      }
      break;
  }

  // Update memory
  for (size_t i = 0; i < change.memoryAddresses.size(); i++) {
    mmu_->requestWrite(change.memoryAddresses[i],
      change.memoryAddressValues[i]);
  }
}

void Core::flushIfNeeded() {
  // Check for flush
  bool euFlush = false;
  uint64_t targetAddress = 0;
  uint64_t lowestInsnId = 0;
  for (const auto& eu : executionUnits_) {
    if (eu.shouldFlush() && (!euFlush || eu.getFlushInsnId() < lowestInsnId)) {
      euFlush = true;
      lowestInsnId = eu.getFlushInsnId();
      targetAddress = eu.getFlushAddress();
    }
  }
  if (euFlush || reorderBuffer_.shouldFlush()) {
    // Flush was requested in an out-of-order stage.
    // Update PC and wipe in-order buffers (Fetch/Decode, Decode/Rename,
    // Rename/Dispatch)

    if (reorderBuffer_.shouldFlush() &&
        (!euFlush || reorderBuffer_.getFlushInsnId() < lowestInsnId)) {
      // If the reorder buffer found an older instruction to flush up to, do
      // that instead
      lowestInsnId = reorderBuffer_.getFlushInsnId();
      targetAddress = reorderBuffer_.getFlushAddress();
    }

    // Check for branch instructions in buffer, and flush them from the BP.
    // Then empty the buffers
    fetchUnit_.flushLoopBuffer();
    fetchUnit_.updatePC(targetAddress);
    branchPredictor_.flushBranchesInBufferFromSelf(fetchToDecodeBuffer_);
    fetchToDecodeBuffer_.fill({});
    fetchToDecodeBuffer_.stall(false);

    branchPredictor_.flushBranchesInBufferFromSelf(decodeToRenameBuffer_);
    decodeToRenameBuffer_.fill(nullptr);
    decodeToRenameBuffer_.stall(false);

    // Instructions in this buffer are already accounted for in the ROB so no
    // need to check for branch instructions in this buffer
    renameToDispatchBuffer_.fill(nullptr);
    renameToDispatchBuffer_.stall(false);

    // Flush everything younger than the bad instruction from the ROB
    reorderBuffer_.flush(lowestInsnId);
    decodeUnit_.purgeFlushed();
    dispatchIssueUnit_.purgeFlushed();
    loadStoreQueue_.purgeFlushed();
    for (auto& eu : executionUnits_) {
      eu.purgeFlushed();
    }

    flushes_++;
  } else if (decodeUnit_.shouldFlush()) {
    // Flush was requested at decode stage
    // Update PC and wipe Fetch/Decode buffer.
    targetAddress = decodeUnit_.getFlushAddress();

    // Check for branch instructions in buffer, and flush them from the BP.
    // Then empty the buffers
    fetchUnit_.flushLoopBuffer();
    fetchUnit_.updatePC(targetAddress);
    branchPredictor_.flushBranchesInBufferFromSelf(fetchToDecodeBuffer_);
    fetchToDecodeBuffer_.fill({});
    fetchToDecodeBuffer_.stall(false);

    flushes_++;
  }
}

CoreStatus Core::getStatus() { return status_; }

void Core::setStatus(CoreStatus newStatus) { status_ = newStatus; }

uint64_t Core::getCurrentTID() const { return currentTID_; }

uint16_t Core::getCoreId() const { return coreId_; }

void Core::setCoreId(uint16_t id) { coreId_ = id; }

void Core::sendSyscall(OS::SyscallInfo syscallInfo) const {
  handleSyscall_(syscallInfo);
}

void Core::receiveSyscallResult(const OS::SyscallResult result) const {
  exceptionHandler_->processSyscallResult(result);
}

uint64_t Core::getCurrentProcTicks() const { return procTicks_; }

void Core::schedule(simeng::OS::cpuContext newContext) {
  currentTID_ = newContext.TID;

  // Program length must be set first: updatePC uses it to decide if fetch has
  // halted
  fetchUnit_.setProgramByteLength(newContext.progByteLen);
  fetchUnit_.updatePC(newContext.pc);

  // The pipeline is empty, so writing through the current mappings sets the
  // architectural state
  for (size_t type = 0; type < newContext.regFile.size(); type++) {
    for (size_t tag = 0; tag < newContext.regFile[type].size(); tag++) {
      mappedRegisterFileSet_.set({(uint8_t)type, (uint16_t)tag},
                                 newContext.regFile[type][tag]);
    }
  }

  status_ = CoreStatus::executing;
  procTicks_ = 0;
  isa_.updateAfterContextSwitch(newContext);
  mmu_->setTid(currentTID_);

  fetchUnit_.unpause();
}

bool Core::interrupt() {
  if (exceptionGenerated_) return false;

  status_ = CoreStatus::switching;
  contextSwitches_++;
  // Stop fetching so the pipeline drains; the PC then stays at the next
  // instruction to run
  fetchUnit_.pause();
  return true;
}

simeng::OS::cpuContext Core::getCurrentContext(bool clearTID) {
  OS::cpuContext newContext;
  newContext.TID = currentTID_;
  newContext.pc = fetchUnit_.getPC();
  // progByteLen doesn't change within a process, so isn't set here

  // Read the architectural registers through the rename mappings
  auto regFileStruc = config::SimInfo::getArchRegStruct();
  newContext.regFile.resize(regFileStruc.size());
  for (size_t type = 0; type < regFileStruc.size(); type++) {
    newContext.regFile[type].resize(regFileStruc[type].quantity);
    for (size_t tag = 0; tag < regFileStruc[type].quantity; tag++) {
      newContext.regFile[type][tag] =
          mappedRegisterFileSet_.get({(uint8_t)type, (uint16_t)tag});
    }
  }

  if (clearTID) currentTID_ = -1;
  return newContext;
}


}  // namespace outoforder
}  // namespace models
}  // namespace simeng
