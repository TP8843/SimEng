#pragma once

#include <cstdint>
#include <map>
#include <queue>
#include <string>
#include <vector>

#include "simeng/ArchitecturalRegisterFileSet.hh"
#include "simeng/Core.hh"
#include "simeng/RegisterFileSet.hh"
#include "simeng/arch/Architecture.hh"
#include "simeng/arch/aarch64/ExceptionHandler.hh"
#include "simeng/arch/riscv/ExceptionHandler.hh"
#include "simeng/memory/MMU.hh"
#include "simeng/span.hh"

namespace simeng {
namespace models {
namespace emulation {

/** An emulation-style core model. Executes each instruction in turn. */
class Core : public simeng::Core {
 public:
  /** Construct an emulation-style core, providing memory interfaces for
   * instructions and data, along with the instruction entry point and an ISA to
   * use. */
  Core(arch::Architecture& isa, std::shared_ptr<memory::MMU> mmu,
       arch::sendSyscallToHandler handleSyscall,
       std::function<void(OS::cpuContext, uint16_t, CoreStatus, uint64_t)>);

  /** Tick the core. */
  void tick() override;

  /** Check the current status of the core. */
  CoreStatus getStatus() override;

  /** Update the current status of the core. */
  void setStatus(CoreStatus newStatus) override;

  /** Get the TID of the Process the core is currently executing. */
  uint64_t getCurrentTID() const override;

  /** Get the unqiue id of the core. */
  uint16_t getCoreId() const override;

  /** Set the unqiue id of the core. */
  void setCoreId(uint16_t id) override;

  /** Retrieve the architectural register file set. */
  const ArchitecturalRegisterFileSet& getArchitecturalRegisterFileSet()
      const override;

  /** Send a syscall to the simulated Operating System's syscall handler. */
  void sendSyscall(OS::SyscallInfo syscallInfo) const override;

  /** This method receives the result of an initiated syscall and communicates
   * the result to the exception handler for post-processing. */
  void receiveSyscallResult(const OS::SyscallResult result) const override;

  /** Retrieve the number of instructions retired. */
  uint64_t getInstructionsRetiredCount() const override;

  /** Retrieve a map of statistics to report. */
  std::map<std::string, std::string> getStats() const override;

  /** Schedule a new Process. */
  void schedule(simeng::OS::cpuContext newContext) override;

  /** Signals core to stop executing the current process.
   * Return Values :
   *  - True  : if succeeded in signaling interrupt
   *  - False : interrupt not scheduled due to on-going exception or system
   * call */
  bool interrupt() override;

  /** Retrieve the number of ticks that have elapsed whilst executing the
   * current process. */
  uint64_t getCurrentProcTicks() const override;

  /** Retrieve the CPU context for the currently scheduled process. */
  simeng::OS::cpuContext getCurrentContext(bool clearTID = false) override;

 private:
  /** Execute an instruction. */
  void execute(std::shared_ptr<Instruction>& uop);

  /** Handle an encountered exception. */
  void handleException(const std::shared_ptr<Instruction>& instruction);

  /** Process the active exception. */
  void processException();

  /** Make sure the FETCH_SIZE bytes at pc_ are in the fetch buffer,
   * requesting the cache line that holds them if not. Returns false while the
   * request is outstanding. */
  bool fetchInstructionBytes();

  /** Discard the fetch buffer, so the next fetch reads memory again. Called
   * whenever the bytes it holds may be stale: a store or syscall memory write
   * overlapping it, an exception, or a context switch. */
  void invalidateFetchBuffer() {
    fetchBuf_.clear();
    fetchBufBase_ = 0;
    fetchPending_ = NO_FETCH;
  }

  /** Whether [addr, addr + size) overlaps the fetch buffer. */
  bool overlapsFetchBuffer(uint64_t addr, uint64_t size) const {
    return !fetchBuf_.empty() && addr < fetchBufBase_ + fetchBuf_.size() &&
           fetchBufBase_ < addr + size;
  }

  /** Try to hand `uop`'s reads/writes to the MMU. Returns true if accepted. */
  bool issueRead(const std::shared_ptr<Instruction>& uop);
  bool issueWrite(const std::shared_ptr<Instruction>& uop);

  /** Finish a store once the MMU has accepted its write. */
  void completeStore(std::shared_ptr<Instruction>& uop);

  /** Write results back and retire `uop`. */
  void writeback(std::shared_ptr<Instruction>& uop);

  /** Create an instance of the exception handler based on the chosen
   * architecture. */
  void exceptionHandlerFactory(config::ISA isa) {
    if (isa == config::ISA::AArch64)
      exceptionHandler_ =
          std::make_unique<simeng::arch::aarch64::ExceptionHandler>(*this);
    else if (isa == config::ISA::RV64)
      exceptionHandler_ =
          std::make_unique<simeng::arch::riscv::ExceptionHandler>(*this);
  }

  /** Apply changes to the process state. */
  void applyStateChange(const OS::ProcessStateChange& change);

  /** The current state the core is in. */
  CoreStatus status_ = CoreStatus::idle;

  /** Unique identifier for the core. */
  // TODO: Unqiue IDs need to be assigned to the cores when we go
  // multicore
  uint16_t coreId_ = 0;

  /** The Core's Memory Management Unit. */
  std::shared_ptr<memory::MMU> mmu_;

  /** The previously generated addresses. */
  std::vector<simeng::memory::MemoryAccessTarget> previousAddresses_;

  /** The length of the available instruction memory. */
  uint64_t programByteLength_ = 0;

  /** The currently used ISA. */
  arch::Architecture& isa_;

  /** The current program counter. */
  uint64_t pc_ = 0;

  /** Sentinel for `fetchPending_`: no instruction fetch outstanding. */
  static constexpr uint64_t NO_FETCH = UINT64_MAX;

  /** Instruction bytes from virtual address `fetchBufBase_` onwards: whole
   * cache lines fetched through the MMU, so most instructions are decoded
   * without a memory request of their own. */
  std::vector<uint8_t> fetchBuf_;

  /** Virtual address of `fetchBuf_[0]`. */
  uint64_t fetchBufBase_ = 0;

  /** Address of the cache line requested and not yet received, or
   * NO_FETCH. */
  uint64_t fetchPending_ = NO_FETCH;

  /** The core's register file set. */
  RegisterFileSet registerFileSet_;

  /** An architectural register file set, serving as a simple wrapper around
   * the register file set. */
  ArchitecturalRegisterFileSet architecturalRegisterFileSet_;

  /** A reusable macro-op vector to fill with uops. */
  MacroOp macroOp_;

  /** An internal buffer for storing one or more uops. */
  std::queue<std::shared_ptr<Instruction>> microOps_;

  /** Indicates whether an exception was generated during the cycle. */
  bool exceptionGenerated_ = false;

  /** The active exception handler. */
  std::unique_ptr<arch::ExceptionHandler> exceptionHandler_;

  /** Callback function passed to the Core class to communicate a syscall
   * generated by the Core's exception handler to the simulated Operating
   * System's syscall handler. */
  arch::sendSyscallToHandler handleSyscall_;

  /** Is the core waiting on a data read? */
  unsigned int pendingReads_ = 0;

  /** The total number of times this core has been ticked. */
  uint64_t ticks_ = 0;

  /** The number of times this core has ticked whilst executing the current
   * process. */
  uint64_t procTicks_ = 0;

  /** The number of instructions executed. */
  uint64_t instructionsExecuted_ = 0;

  /** The number of branches executed. */
  uint64_t branchesExecuted_ = 0;

  /** The number of ticks whilst in an idle state. */
  uint64_t idle_ticks_ = 0;

  /** Number of times a context switch was performed. */
  uint64_t contextSwitches_ = 0;

  /** TID of the process currently executing on the core. */
  uint64_t currentTID_ = -1;

  std::function<void(OS::cpuContext, uint16_t, CoreStatus, uint64_t)>
      updateCoreDescInOS_;

  /** The number of in-flight store-conditional requests. */
  uint64_t inFlightStoreCondReqs_ = 0;

  uint64_t subInsns_ = 0;

  /** The front uop's read/write request must be reissued. */
  bool readRequestPending_ = false;
  bool writeRequestPending_ = false;

  /** Cache line width: the unit in which instructions are fetched. */
  uint64_t cacheLineWidth_ = 0;
};

}  // namespace emulation
}  // namespace models
}  // namespace simeng
