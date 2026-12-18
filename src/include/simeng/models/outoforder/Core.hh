#pragma once

#include "simeng/ArchitecturalRegisterFileSet.hh"
#include "simeng/Core.hh"
#include "simeng/OS/Process.hh"
#include "simeng/RegisterFileSet.hh"
#include "simeng/arch/ExceptionHandler.hh"
#include "simeng/arch/aarch64/ExceptionHandler.hh"
#include "simeng/arch/riscv/ExceptionHandler.hh"
#include "simeng/pipeline/DecodeUnit.hh"
#include "simeng/pipeline/DispatchIssueUnit.hh"
#include "simeng/pipeline/ExecuteUnit.hh"
#include "simeng/pipeline/FetchUnit.hh"
#include "simeng/pipeline/LoadStoreQueue.hh"
#include "simeng/pipeline/MappedRegisterFileSet.hh"
#include "simeng/pipeline/PipelineBuffer.hh"
#include "simeng/pipeline/PortAllocator.hh"
#include "simeng/pipeline/RegisterAliasTable.hh"
#include "simeng/pipeline/RenameUnit.hh"
#include "simeng/pipeline/ReorderBuffer.hh"
#include "simeng/pipeline/WritebackUnit.hh"

namespace simeng {
namespace models {
namespace outoforder {

/** An out-of-order pipeline core model. Provides a 6-stage pipeline: Fetch,
 * Decode, Rename, Dispatch/Issue, Execute, Writeback. */
class Core : public simeng::Core {
 public:
  /** Construct a core model, providing the process memory, and an ISA, branch
   * predictor, and port allocator to use. */
  Core(arch::Architecture& isa, BranchPredictor& branchPredictor,
       std::shared_ptr<memory::MMU> mmu, pipeline::PortAllocator& portAllocator,
       arch::sendSyscallToHandler handleSyscall,
       std::function<void(OS::cpuContext, uint16_t, CoreStatus, uint64_t)>
           updateCoreDescInOS,
       ryml::ConstNodeRef config = config::SimInfo::getConfig());

  /** Tick the core. Ticks each of the pipeline stages sequentially, then ticks
   * the buffers between them. Checks for and executes pipeline flushes at the
   * end of each cycle. */
  void tick() override;

  /** Retrieve the architectural register file set. */
  const ArchitecturalRegisterFileSet& getArchitecturalRegisterFileSet()
      const override;

  /** Retrieve the number of instructions retired. */
  uint64_t getInstructionsRetiredCount() const override;

  /** Generate a map of statistics to report. */
  std::map<std::string, std::string> getStats() const override;

  /** Get the current status of the core. */
  CoreStatus getStatus() override;

  /** Set the current status of the core. */
  void setStatus(CoreStatus newStatus) override;

  /** Get the TID of the Process the core is currently executing. */
  uint64_t getCurrentTID() const override;

  /** Get the unique ID of the core. */
  uint16_t getCoreId() const override;

  /** Set the unique ID of the core. */
  void setCoreId(uint16_t id) override;

  /** Send a syscall to the simulated OS syscall handler. */
  void sendSyscall(OS::SyscallInfo syscallInfo) const override;

  /** Pass the result of a syscall to the exception handler. */
  void receiveSyscallResult(const OS::SyscallResult result) const override;

  /** Schedule a new Process to the core. */
  void schedule(simeng::OS::cpuContext newContext) override;

  /** Start draining the pipeline so the current Process can be switched out.
   * Returns false (and does nothing) while an exception is being handled. */
  bool interrupt() override;

  /** Retrieve the number of ticks spent executing the current Process. */
  uint64_t getCurrentProcTicks() const override;

  /** Retrieve the CPU context for the current Process. */
  simeng::OS::cpuContext getCurrentContext(bool clearTID = false) override;

 private:
  /** Raise an exception to the core, providing the generating instruction. */
  void raiseException(const std::shared_ptr<Instruction>& instruction);

  /** Flush the pipeline behind an exception raised during the cycle and pass
   * it to the exception handler. */
  void handleException();

  /** Tick the exception handler, and apply its result once it completes. */
  void processException();

  /** Apply changes to the process state from an exception handler. */
  void applyStateChange(const OS::ProcessStateChange& change);

  /** Whether the pipeline is empty, so the current Process can be switched
   * out. */
  bool isDrained() const;

  /** Inspect units and flush pipelines if required. */
  void flushIfNeeded();

  /** Create the ISA's exception handler (kept for the core's lifetime). */
  void exceptionHandlerFactory(config::ISA isa) {
    switch (isa) {
      case config::ISA::AArch64:
        exceptionHandler_ =
            std::make_unique<arch::aarch64::ExceptionHandler>(*this);
        break;
      case config::ISA::RV64:
        exceptionHandler_ =
            std::make_unique<arch::riscv::ExceptionHandler>(*this);
        break;
    }
  }

  /** The core's ISA. */
  arch::Architecture& isa_;

  /** The core's MMU. */
  std::shared_ptr<memory::MMU> mmu_;

  const std::vector<simeng::RegisterFileStructure> physicalRegisterStructures_;

  const std::vector<uint16_t> physicalRegisterQuantities_;

  /** The core's register file set. */
  RegisterFileSet registerFileSet_;

  /** The core's register alias table. */
  pipeline::RegisterAliasTable registerAliasTable_;

  /** The mapped register file set. */
  pipeline::MappedRegisterFileSet mappedRegisterFileSet_;

  /** The buffer between fetch and decode. */
  pipeline::PipelineBuffer<MacroOp> fetchToDecodeBuffer_;

  /** The buffer between decode and rename. */
  pipeline::PipelineBuffer<std::shared_ptr<Instruction>> decodeToRenameBuffer_;

  /** The buffer between rename and dispatch/issue. */
  pipeline::PipelineBuffer<std::shared_ptr<Instruction>>
      renameToDispatchBuffer_;

  /** The issue ports; single-width buffers between issue and execute. */
  std::vector<pipeline::PipelineBuffer<std::shared_ptr<Instruction>>>
      issuePorts_;

  /** The completion slots; single-width buffers between execute and writeback.
   */
  std::vector<pipeline::PipelineBuffer<std::shared_ptr<Instruction>>>
      completionSlots_;

  /** The fetch unit; fetches instructions from memory. */
  pipeline::FetchUnit fetchUnit_;

  /** The decode unit; decodes instructions into uops and reads operands. */
  pipeline::DecodeUnit decodeUnit_;

  /** The rename unit; renames instruction registers. */
  pipeline::RenameUnit renameUnit_;

  /** The dispatch/issue unit; dispatches instructions to the reservation
   * station, reads operands, and issues ready instructions to the execution
   * unit. */
  pipeline::DispatchIssueUnit dispatchIssueUnit_;

  /** The set of execution units; executes uops and sends to writeback, also
   * forwarding results to dispatch/issue. */
  std::vector<pipeline::ExecuteUnit> executionUnits_;

  /** The writeback unit; writes uop results to the register files. */
  pipeline::WritebackUnit writebackUnit_;

  /** The core's reorder buffer. */
  pipeline::ReorderBuffer reorderBuffer_;

  /** The core's load/store queue. */
  pipeline::LoadStoreQueue loadStoreQueue_;

  /** The port allocator unit; allocates a port that an instruction will be
   * issued from based on a defined algorithm. */
  pipeline::PortAllocator& portAllocator_;

  /** Core commit width; maximum number of instruction that can be committed per
   * cycle. */
  uint64_t commitWidth_ = 0;

  /** The number of times the pipeline has been flushed. */
  uint64_t flushes_ = 0;

  /** Whether an exception was generated during the cycle. */
  bool exceptionGenerated_ = false;

  /** A pointer to the instruction responsible for generating the exception. */
  std::shared_ptr<Instruction> exceptionGeneratingInstruction_;

  /** Reference to the current branch predictor */
  BranchPredictor& branchPredictor_;

  /** Handler for exception generation and resolution. */
  std::unique_ptr<arch::ExceptionHandler> exceptionHandler_;

  /** Function pointer for sending syscalls to the OS. */
  arch::sendSyscallToHandler handleSyscall_;

  /** Function pointer for updating the OS's core descriptor. */
  std::function<void(OS::cpuContext, uint16_t, CoreStatus, uint64_t)>
      updateCoreDescInOS_;

  /** Current status of the core */
  CoreStatus status_ = CoreStatus::idle;

  uint16_t coreId_ = 0;
  uint64_t currentTID_ = -1;
  uint64_t ticks_ = 0;
  uint64_t procTicks_ = 0;
  uint64_t idle_ticks_ = 0;
  uint64_t contextSwitches_ = 0;
};

}  // namespace outoforder
}  // namespace models
}  // namespace simeng
