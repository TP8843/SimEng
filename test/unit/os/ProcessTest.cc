#include <unistd.h>

#include <cstdlib>
#include <cstring>

#include "../ConfigInit.hh"
#include "../TempFile.hh"
#include "gtest/gtest.h"
#include "simeng/Elf.hh"
#include "simeng/OS/Constants.hh"
#include "simeng/OS/MemRegion.hh"
#include "simeng/OS/Process.hh"
#include "simeng/OS/SimOS.hh"
#include "simeng/OS/Vma.hh"
#include "simeng/memory/Mem.hh"
#include "simeng/memory/SimpleMem.hh"
#include "simeng/util/Math.hh"

using namespace simeng::OS::defaults;

namespace {
class ProcessTest : public ::testing::Test {
 protected:
  void initConfig(uint64_t dramSize = 4194304, uint64_t stackSize = 10000,
                  simeng::config::ISA isa = simeng::config::ISA::AArch64) {
    simeng::ConfigInit configInit(isa,
                                  "{Core: {Simulation-Mode: emulation}, "
                                  "Process-Image: {Stack-Size: " +
                                      std::to_string(stackSize) +
                                      "}, "
                                      "Memory-Hierarchy: {DRAM: {Size: " +
                                      std::to_string(dramSize) +
                                      "}},"
                                      "CPU-Info: {Generate-Special-Dir: False},"
                                      "Environment-Variables: [\"A=1\"]}");
  }

  void SetUp() override { initConfig(); }

  void makeOS(std::string executablePath = std::string(),
              std::vector<std::string> args = std::vector<std::string>()) {
    const size_t memorySize = simeng::config::SimInfo::getValue<size_t>(
        simeng::config::SimInfo::getConfig()["Memory-Hierarchy"]["DRAM"]
                                            ["Size"]);

    memory_ = std::make_shared<simeng::memory::SimpleMem>(memorySize);

    executablePath_ =
        executablePath.empty() ? defaultExecutablePath_ : executablePath;

    // Create the instance of the OS
    os_ = std::make_shared<simeng::OS::SimOS>(
        memory_, executablePath_, args, [](const simeng::OS::SyscallResult) {},
        []() {});

    process_ = os_->getProcess(1);
  }

  std::vector<char> readVirt(const std::shared_ptr<simeng::OS::Process>& proc,
                             uint64_t vaddr, size_t size) {
    std::vector<char> out;
    while (size > 0) {
      uint64_t chunk =
          std::min<uint64_t>(size, PAGE_SIZE - (vaddr % PAGE_SIZE));
      uint64_t paddr = proc->translate(vaddr);
      EXPECT_FALSE(simeng::OS::masks::faults::hasFault(paddr))
          << std::hex << vaddr;
      if (simeng::OS::masks::faults::hasFault(paddr))
        return std::vector<char>(size, '\0');

      auto bytes = memory_->getUntimedData(paddr, chunk);
      out.insert(out.end(), bytes.begin(), bytes.end());
      vaddr += chunk;
      size -= chunk;
    }
    return out;
  }

  std::string readString(const std::shared_ptr<simeng::OS::Process>& proc,
                         uint64_t vaddr) {
    std::string s;
    for (char c; (c = readVirt(proc, vaddr++, 1)[0]) != 0;) s += c;
    return s;
  }

  uint64_t readU64(const std::shared_ptr<simeng::OS::Process>& proc,
                   uint64_t vaddr) {
    uint64_t v;
    std::memcpy(&v, readVirt(proc, vaddr, sizeof(uint64_t)).data(),
                sizeof(uint64_t));
    return v;
  }

  std::shared_ptr<simeng::OS::SimOS> os_;
  std::shared_ptr<simeng::OS::Process> process_;
  std::shared_ptr<simeng::memory::Mem> memory_;
  std::string executablePath_;
  std::string defaultExecutablePath_ =
      SIMENG_SOURCE_DIR "/test/unit/data/stream-aarch64.elf";
};

TEST_F(ProcessTest, LoadsElf) {
  makeOS();
  ASSERT_TRUE(process_->isValid());
  EXPECT_EQ(process_->getEntryPoint(), 0x402db8);
  EXPECT_EQ(process_->context_.pc, 0x402db8);

  EXPECT_EQ(process_->context_.sp, process_->getStackPointer());
  EXPECT_EQ(process_->getHeapStart(), 0x4d0000);

  EXPECT_LT(process_->getHeapStart(), process_->getMmapStart());
  EXPECT_LT(process_->getMmapStart(), process_->getStackPointer());
}

TEST_F(ProcessTest, PathWithDotIsResolved) {
  makeOS(SIMENG_SOURCE_DIR "/test/unit/../unit/data/./stream-aarch64.elf");
  EXPECT_EQ(os_->getProcess(1)->getPath(), defaultExecutablePath_);
}

TEST_F(ProcessTest, RelativePathIsResolved) {
  char oldCwd[PATH_MAX_LEN];
  ASSERT_NE(getcwd(oldCwd, sizeof(oldCwd)), nullptr);

  ASSERT_EQ(chdir(SIMENG_SOURCE_DIR "/test/unit"), 0);
  makeOS("data/stream-aarch64.elf");
  ASSERT_EQ(chdir(oldCwd), 0);

  EXPECT_EQ(process_->getPath()[0], '/');
  EXPECT_EQ(process_->getPath(),
            SIMENG_SOURCE_DIR "/test/unit/data/stream-aarch64.elf");
}

TEST_F(ProcessTest, SymlinkIsResolved) {
  TempFile tmp("");

  ASSERT_EQ(unlink(tmp.path().c_str()), 0);
  ASSERT_EQ(symlink(defaultExecutablePath_.c_str(), tmp.path().c_str()), 0);
  makeOS(tmp.path());
  EXPECT_EQ(process_->getPath(), defaultExecutablePath_);
}

TEST_F(ProcessTest, MissingFileExits) {
  std::string path;
  {
    TempFile tmp("");
    path = tmp.path();
  }
  EXPECT_EXIT(makeOS(path), ::testing::ExitedWithCode(1),
              "Cannot resolve executable path");
}

TEST_F(ProcessTest, SegmentsLoaded) {
  makeOS();
  simeng::Elf elf(defaultExecutablePath_);

  for (const auto& phdr : elf.getExecutable()->loadable_phdrs) {
    SCOPED_TRACE("segment at vaddr " + std::to_string(phdr.p_vaddr));

    // File-backed part matches the file
    EXPECT_EQ(readVirt(process_, phdr.p_vaddr, phdr.p_filesz), phdr.data);

    // Rest of the segment (.bss) is zero
    uint64_t bss = phdr.p_memsz - phdr.p_filesz;
    EXPECT_EQ(readVirt(process_, phdr.p_vaddr + phdr.p_filesz, bss),
              std::vector<char>(bss, '\0'));
  }
}

TEST_F(ProcessTest, InitialStack) {
  makeOS();
  simeng::Elf elf(defaultExecutablePath_);

  uint64_t currAddr = process_->getStackPointer();

  // Should be aligned
  EXPECT_EQ(currAddr % 16, 0);

  // Argc = 1
  EXPECT_EQ(readU64(process_, currAddr), 1);

  currAddr += 8;
  EXPECT_EQ(readString(process_, readU64(process_, currAddr)),
            defaultExecutablePath_);

  currAddr += 8;
  EXPECT_EQ(readU64(process_, currAddr), 0u);

  // Read through envp
  currAddr += 8;
  std::vector<std::string> envp;
  while (readU64(process_, currAddr) != 0) {
    envp.push_back(readString(process_, readU64(process_, currAddr)));
    currAddr += 8;
  }
  ASSERT_EQ(envp.size(), 1u);
  EXPECT_EQ(envp[0], "A=1");

  // Check AT_PAGESZ
  currAddr += 8;
  EXPECT_EQ(readU64(process_, currAddr), simeng::OS::auxVec::AT_PAGESZ);
  currAddr += 8;
  EXPECT_EQ(readU64(process_, currAddr), PAGE_SIZE);

  // Check AT_PHDR
  currAddr += 8;
  EXPECT_EQ(readU64(process_, currAddr), simeng::OS::auxVec::AT_PHDR);
  currAddr += 8;
  EXPECT_EQ(readU64(process_, currAddr), 0x400040);

  // Check AT_PHENT
  currAddr += 8;
  EXPECT_EQ(readU64(process_, currAddr), simeng::OS::auxVec::AT_PHENT);
  currAddr += 8;
  EXPECT_EQ(readU64(process_, currAddr),
            elf.getExecutable()->elf_header.e_phentsize);

  // Check AT_PHNUM
  currAddr += 8;
  EXPECT_EQ(readU64(process_, currAddr), simeng::OS::auxVec::AT_PHNUM);
  currAddr += 8;
  EXPECT_EQ(readU64(process_, currAddr),
            elf.getExecutable()->elf_header.e_phnum);

  // Check AT_BASE (0, static binary)
  currAddr += 8;
  EXPECT_EQ(readU64(process_, currAddr), simeng::OS::auxVec::AT_BASE);
  currAddr += 8;
  EXPECT_EQ(readU64(process_, currAddr), 0);

  // Check AT_ENTRY
  currAddr += 8;
  EXPECT_EQ(readU64(process_, currAddr), simeng::OS::auxVec::AT_ENTRY);
  currAddr += 8;
  EXPECT_EQ(readU64(process_, currAddr),
            elf.getExecutable()->elf_header.e_entry);

  // Check AT_NULL
  currAddr += 8;
  EXPECT_EQ(readU64(process_, currAddr), simeng::OS::auxVec::AT_NULL);
}

TEST_F(ProcessTest, Arguments) {
  makeOS(defaultExecutablePath_, std::vector<std::string>{"a", "bc"});

  uint64_t currAddr = process_->getStackPointer();

  // Should be aligned
  EXPECT_EQ(currAddr % 16, 0);

  // Argc = 3
  EXPECT_EQ(readU64(process_, currAddr), 3);

  currAddr += 8;
  EXPECT_EQ(readString(process_, readU64(process_, currAddr)),
            defaultExecutablePath_);

  currAddr += 8;
  EXPECT_EQ(readString(process_, readU64(process_, currAddr)), "a");

  currAddr += 8;
  EXPECT_EQ(readString(process_, readU64(process_, currAddr)), "bc");

  currAddr += 8;
  EXPECT_EQ(readU64(process_, currAddr), 0u);
}

TEST_F(ProcessTest, Vmas) {
  makeOS(defaultExecutablePath_);
  simeng::Elf elf(defaultExecutablePath_);
  std::shared_ptr<simeng::OS::MemRegion> memRegion = process_->getMemRegion();

  // VMA for each loadable segment plus the program stack
  EXPECT_EQ(memRegion->getVMASize(),
            elf.getExecutable()->loadable_phdrs.size() + 1);

  // Check that the loadable segments are mapped
  for (auto& phdr : elf.getExecutable()->loadable_phdrs) {
    simeng::OS::VMA vma =
        process_->getMemRegion()->getVMAFromAddr(phdr.p_vaddr);
    uint64_t start = downAlign(phdr.p_vaddr, PAGE_SIZE);
    EXPECT_EQ(vma.vmStart_, start);
    EXPECT_EQ(vma.vmSize_,
              upAlign(phdr.p_vaddr + phdr.p_memsz, PAGE_SIZE) - start);
  }

  // Stack VMA
  uint64_t stackEnd = 1ull << 48;
  uint64_t stackSize = upAlign(10000, PAGE_SIZE);
  uint64_t stackStart = stackEnd - stackSize;
  simeng::OS::VMA stackVma =
      process_->getMemRegion()->getVMAFromAddr(stackStart);
  EXPECT_EQ(stackVma.vmStart_, stackStart);
  EXPECT_EQ(stackVma.vmSize_, stackSize);
}

TEST_F(ProcessTest, NonElfExits) {
  TempFile tempFile("Ceci n'est pas un fichier ELF");

  EXPECT_EXIT(makeOS(tempFile.path()), ::testing::ExitedWithCode(1),
              "Elf magic does not match");
}

TEST_F(ProcessTest, OutOfMemory) {
  initConfig(200000);
  EXPECT_EXIT(makeOS(), ::testing::ExitedWithCode(1),
              "Cannot allocate more page frames");
}

// Stack-Size is honoured exactly (rounded up to a page, no hidden minimum) on
// both ISAs. RISC-V used to ignore it and always use 8 MiB.
TEST_F(ProcessTest, StackSizeFromConfig) {
  const uint64_t stackSize = 2 * PAGE_SIZE;
  const uint64_t stackTop = 1ull << 48;
  uint32_t code[4] = {0x00000013, 0x00000013, 0x00000013, 0x00000013};

  for (auto isa : {simeng::config::ISA::RV64, simeng::config::ISA::AArch64}) {
    SCOPED_TRACE(isa == simeng::config::ISA::RV64 ? "RV64" : "AArch64");
    initConfig(4194304, stackSize, isa);

    const size_t memorySize = simeng::config::SimInfo::getValue<size_t>(
        simeng::config::SimInfo::getConfig()["Memory-Hierarchy"]["DRAM"]
                                            ["Size"]);

    memory_ = std::make_shared<simeng::memory::SimpleMem>(memorySize);

    // Create the instance of the OS
    os_ = std::make_shared<simeng::OS::SimOS>(
        memory_,
        simeng::span<char>(reinterpret_cast<char*>(code), sizeof(code)),
        [](const simeng::OS::SyscallResult) {}, []() {});

    process_ = os_->getProcess(1);

    simeng::OS::VMA stack =
        process_->getMemRegion()->getVMAFromAddr(stackTop - 1);
    EXPECT_EQ(stack.vmStart_, stackTop - stackSize);
    EXPECT_EQ(stack.vmEnd_, stackTop);
    EXPECT_GT(process_->getStackPointer(), stackTop - stackSize);
  }
}

TEST_F(ProcessTest, StackTooSmallExits) {
  std::string longArg(2 * PAGE_SIZE, 'a');
  EXPECT_EXIT(makeOS(defaultExecutablePath_, {longArg}),
              ::testing::ExitedWithCode(1), "exceeds Stack-Size");
}

TEST_F(ProcessTest, ElfIsaMismatchExits) {
  std::string mismatchedPath =
      SIMENG_SOURCE_DIR "/test/unit/data/stream-aarch64.elf";

  initConfig(4194304, 10000, simeng::config::ISA::RV64);
  EXPECT_EXIT(makeOS(mismatchedPath), ::testing::ExitedWithCode(1),
              "is AArch64 but the configured ISA is");
}

}  // namespace
