#pragma once

#include <iostream>
#include <map>
#include <string>

#include "simeng/ArchitecturalRegisterFileSet.hh"
#include "simeng/OS/SyscallHandler.hh"
#include "simeng/config/SimInfo.hh"

namespace simeng {

namespace arch {
// Forward declare Architecture and ExceptionHandler classes.
class Architecture;
class ExceptionHandler;
}  // namespace arch

/** The possible execution states of a core, as tracked by SimOS. */
enum CoreStatus : uint8_t { halted, idle, executing, switching };

/*  The number of bytes fetched each cycle. */
#define FETCH_SIZE 4

/** An abstract core model. */
class Core {
 public:
  virtual ~Core() {}

  /** Tick the core. */
  virtual void tick() = 0;

  /** Get the current status of the core. */
  virtual CoreStatus getStatus() = 0;

  /** Set the current status of the core. */
  virtual void setStatus(CoreStatus newStatus) = 0;

  /** Get the TID of the Process the core is currently executing. */
  virtual uint64_t getCurrentTID() const = 0;

  /** Get the unique ID of the core. */
  virtual uint16_t getCoreId() const = 0;

  /** Set the unique ID of the core. */
  virtual void setCoreId(uint16_t id) = 0;

  /** Retrieve the architectural register file set. */
  virtual const ArchitecturalRegisterFileSet& getArchitecturalRegisterFileSet()
      const = 0;

  /** Send a syscall to the simulated OS syscall handler. */
  virtual void sendSyscall(OS::SyscallInfo syscallInfo) const = 0;

  /** Receive the result of an initiated syscall and communicate it to the
   *  exception handler for post-processing. */
  virtual void receiveSyscallResult(const OS::SyscallResult result) const = 0;

  /** Retrieve the number of instructions retired. */
  virtual uint64_t getInstructionsRetiredCount() const = 0;

  /** Retrieve a map of statistics to report. */
  virtual std::map<std::string, std::string> getStats() const = 0;

  /** Schedule a new Process to the core. */
  virtual void schedule(simeng::OS::cpuContext newContext) = 0;

  /** Signals core to stop executing the current Process.
   *  Return Values :
   *  - True  : interrupt successfully scheduled
   *  - False : not scheduled due to ongoing syscall or exception.
   */
  virtual bool interrupt() = 0;

  /** Retrieve the number of ticks that have elapsed whilst executing the current Process. */
  virtual uint64_t getCurrentProcTicks() const = 0;

  /** Retrieve the CPU context for the current Process. */
  virtual simeng::OS::cpuContext getCurrentContext(bool clearTID = false) = 0;

  template <class T>
  std::string FormatWithCommas(T value) const {
      std::stringstream ss;
      ss.imbue(std::locale(""));
      ss << std::fixed << value;
      return ss.str();
  }
};

}  // namespace simeng
