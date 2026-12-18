#pragma once

#include <ftw.h>

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "llvm/MC/MCAsmBackend.h"
#include "llvm/MC/MCAsmInfo.h"
#include "llvm/MC/MCCodeEmitter.h"
#include "simeng/OS/SimOS.hh"
#include "simeng/OperandBypassMap.hh"
#include "simeng/Port.hh"
#include "simeng/branchpredictors/BranchPredictor.hh"
#include "simeng/memory/Mem.hh"

#if defined(__clang__)
// Prevent errors due to warnings in included file when using clang
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wall"
#endif

#include "llvm/MC/MCContext.h"

#if defined(__clang__)
// Allow errors again
#pragma clang diagnostic pop
#endif

#include "llvm/MC/MCInstrInfo.h"
#include "llvm/MC/MCObjectFileInfo.h"
#include "llvm/MC/MCObjectWriter.h"
#include "llvm/MC/MCParser/MCAsmParser.h"
#include "llvm/MC/MCParser/MCTargetAsmParser.h"
#include "llvm/MC/MCRegisterInfo.h"
#include "llvm/MC/MCStreamer.h"
#include "llvm/Object/ELF.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/SourceMgr.h"
#include "llvm/Support/TargetSelect.h"
#include "simeng/ArchitecturalRegisterFileSet.hh"
#include "simeng/Core.hh"
#include "simeng/arch/Architecture.hh"
#include "simeng/pipeline/PortAllocator.hh"
#include "simeng/version.hh"

#if SIMENG_LLVM_VERSION < 14
#include "llvm/Support/TargetRegistry.h"
#else
#include "llvm/MC/MCSubtargetInfo.h"
#include "llvm/MC/TargetRegistry.h"
#endif

/** The different types of core model that can be used in tests. */
enum CoreType { EMULATION, INORDER, OUTOFORDER };

/** Recursively delete 'path' (files and directories, without following
 * symlinks). */
inline void removeAll(const std::string& path) {
  nftw(
      path.c_str(),
      [](const char* fpath, const struct stat*, int, struct FTW*) {
        return std::remove(fpath);
      },
      16, FTW_DEPTH | FTW_PHYS);
}

/** The base class for all regression tests.
 *
 * This is a googletest fixture which is parameterisable on a builtin core
 * model type. Subclasses will override routines that require
 * architecture-specific knowledge.
 *
 * This class is responsible for assembling test source and running the
 * resulting flat binary through an instance of the target core model. Helper
 * methods are provided to query the state of the core and memory after
 * execution has completed.
 */
class RegressionTest
    : public ::testing::TestWithParam<std::tuple<CoreType, std::string>> {
 protected:
  virtual ~RegressionTest();

  virtual void SetUp() override;

  virtual void TearDown() override;

  /** Generate a default YAML-formatted configuration. */
  virtual void generateConfig() const = 0;

  /** Instantiate an ISA specific architecture. */
  virtual std::unique_ptr<simeng::arch::Architecture> createArchitecture()
      const = 0;

  /** Create a port allocator for an out-of-order core model. */
  virtual std::unique_ptr<simeng::pipeline::PortAllocator> createPortAllocator(
    ryml::ConstNodeRef config =
        simeng::config::SimInfo::getConfig()) const = 0;

  /** Create an operand bypass map for an out-of-order core model. */
  virtual std::unique_ptr<simeng::OperandBypassMap> createOperandBypassMap(
      ryml::ConstNodeRef config =
          simeng::config::SimInfo::getConfig()) const = 0;

  /** Run the assembly in `source`, building it for the target `triple` and ISA
   * extensions. */
  void run(const char* source, const char* triple, const char* extensions);

  /** Predecode the first instruction in source and check the assigned group
   * matches the expectation. */
  void checkGroup(const char* source, const char* triple,
                  const char* extensions,
                  const std::vector<uint16_t>& expectedGroups);

  /** Get the value of an architectural register. */
  template <typename T>
  T getRegister(simeng::Register reg) const {
    return core_->getArchitecturalRegisterFileSet().get(reg).get<T>();
  }

  /** Get a pointer to the value of an architectural vector register. */
  template <typename T>
  const T* getVectorRegister(simeng::Register reg) const {
    return core_->getArchitecturalRegisterFileSet().get(reg).getAsVector<T>();
  }

  /** Get a value from process memory at `address`. */
  template <typename T>
  T getMemoryValue(uint64_t address) const {
    EXPECT_LE(address + sizeof(T), processMemorySize_);
    uint64_t addr = process_->translate(address);
    std::vector<char> mem = memory_->getUntimedData(addr, sizeof(T));
    T dest{};
    std::memcpy(&dest, mem.data(), sizeof(T));
    return dest;
  }

  /** Get a block of memory from process memory starting at `address` and of size `size`. */
  std::vector<char> getMemoryData(uint64_t address, size_t size) const {
    EXPECT_LE(address + size, processMemorySize_);
    uint64_t addr = process_->translate(address);
    std::vector<char> mem = memory_->getUntimedData(addr, size);
    return mem;
  }

  uint64_t getMemorySize() const {
    return memory_->getMemorySize();
  }

  /** The initial data to populate the heap with. */
  std::vector<char> initialHeapData_;

  /** The process to be executed. */
  std::shared_ptr<simeng::OS::Process> process_;

  /** The OS instance to use for the test. */
  std::shared_ptr<simeng::OS::SimOS> OS_ = nullptr;

  /** The output written to stdout during the test. */
  std::string stdout_;

  /** The flat binary produced by assembling the test source. */
  uint8_t* code_ = nullptr;

  /** The number of ticks that were run before the test program completed. */
  uint64_t numTicks_ = 0;

  /** The maximum number of ticks to run before aborting the test. */
  uint64_t maxTicks_ = 10'000'000;

  /** Pointer to be instantiated for the architecture. */
  std::unique_ptr<simeng::arch::Architecture> architecture_ = nullptr;

 private:
  /** Assemble test source to a flat binary for the given triple and ISA
   * extensions. */
  void assemble(const char* source, const char* triple, const char* extensions);

  /* Pointer to be instantiated for the port allocator. */
  std::unique_ptr<simeng::pipeline::PortAllocator> portAllocator_ = nullptr;

  /* Pointer to be instantiated for the branch predictor. */
  std::unique_ptr<simeng::BranchPredictor> predictor_ = nullptr;

  /** Memory model to use for the test. */
  std::shared_ptr<simeng::memory::Mem> memory_ = nullptr;

  std::unique_ptr<simeng::PortMediator<std::unique_ptr<simeng::memory::MemPacket>>> memPort_ = nullptr;

  /** Pointer to be instantiated for the core. */
  std::shared_ptr<simeng::Core> core_ = nullptr;

  /** Pointer to be instantiated for the core proxy. */
  std::shared_ptr<simeng::OS::CoreProxy> proxy_ = nullptr;

  /** The size of the process memory in bytes. */
  size_t processMemorySize_ = 0;

  bool stdoutCaptured_ = false;

  /** True if the test program finished running. */
  bool programFinished_ = false;

  /** The size of the assembled flat binary in bytes. */
  size_t codeSize_ = 0;

  // /** The entry point of the process. */
  // uint64_t entryPoint_ = 0;
};
