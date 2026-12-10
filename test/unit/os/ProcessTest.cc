#include <unistd.h>
#include <cstdlib>

#include "../ConfigInit.hh"
#include "../TempFile.hh"
#include "gtest/gtest.h"
#include "simeng/OS/Process.hh"
#include "simeng/OS/SyscallHandler.hh"
#include "simeng/OS/SimOS.hh"
#include "simeng/memory/Mem.hh"
#include "simeng/memory/SimpleMem.hh"

namespace {
class ProcessTest : public ::testing::Test {
 protected:
  void SetUp() override {
    simeng::ConfigInit configInit(
      simeng::config::ISA::AArch64,
      "{Core: {Simulation-Mode: emulation, Vector-Length: 128, "
      "Streaming-Vector-Length: 128}, "
      "Process-Image: {Stack-Size: 10000}, "
      "Memory-Hierarchy: {DRAM: {Size: 4194304}},"
      "CPU-Info: {Generate-Special-Dir: False}}");

    const size_t memorySize = simeng::config::SimInfo::getValue<size_t>(
      simeng::config::SimInfo::getConfig()["Memory-Hierarchy"]["DRAM"]
                                          ["Size"]);
    
    memory_ = std::make_shared<simeng::memory::SimpleMem>(memorySize);
  }

  void makeOS(std::string executablePath = std::string()) {
    executablePath_ = executablePath.empty() ? defaultExecutablePath_ : executablePath;

    // Create the instance of the OS
    os_ = std::make_shared<simeng::OS::SimOS>(
      memory_, 
      executablePath_,
      std::vector<std::string>(),
      [](const simeng::OS::SyscallResult) {}, 
      []() {});

    process_ = os_->getProcess(1);
  }

  std::vector<char> readVirt(const std::shared_ptr<simeng::OS::Process>& proc,
    uint64_t vaddr, size_t size) {
    std::vector<char> out;
    while (size > 0) {
      uint64_t chunk = std::min<uint64_t>(
        size, simeng::OS::defaults::PAGE_SIZE - (vaddr % simeng::OS::defaults::PAGE_SIZE));
      uint64_t paddr = proc->translate(vaddr);
      auto bytes = memory_->getUntimedData(paddr, chunk);

      out.insert(out.end(), bytes.begin(), bytes.end());
      vaddr += chunk;
      size -= chunk;
    }
    return out;
  }

  std::shared_ptr<simeng::OS::SimOS> os_;
  std::shared_ptr<simeng::OS::Process> process_;
  std::shared_ptr<simeng::memory::Mem> memory_;
  std::string executablePath_;
  std::string defaultExecutablePath_ = SIMENG_SOURCE_DIR "/test/unit/data/stream-aarch64.elf";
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
  EXPECT_EQ(process_->getPath()[0], '/');
  EXPECT_EQ(process_->getPath(), SIMENG_SOURCE_DIR "/test/unit/data/stream-aarch64.elf");
  ASSERT_EQ(chdir(oldCwd), 0);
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
  EXPECT_EXIT(makeOS(path), ::testing::ExitedWithCode(1), "Cannot resolve executable path");
}

TEST_F(ProcessTest, SegmentsLoaded) {
  makeOS();
  simeng::Elf elf(defaultExecutablePath_);

  for (const auto& phdr : elf.getExecutable()->loadable_phdrs) {
    SCOPED_TRACE("segment at vaddr " + std::to_string(phdr.p_vaddr));

    // File-backed part matches the file
    EXPECT_EQ(readVirt(process_, phdr.p_paddr, phdr.p_filesz), phdr.data);

    // Rest of the segment (.bss) is zero
    uint64_t bss = phdr.p_memsz - phdr.p_filesz;
    EXPECT_EQ(readVirt(process_, phdr.p_paddr + phdr.p_filesz, bss), std::vector<char>(bss, '\0'));
  }
}

TEST_F(ProcessTest, InitialStack) {
  makeOS();
  simeng::Elf elf(defaultExecutablePath_);
  
  uint64_t currAddr = process_->getStackPointer();
  uint64_t value;
  
  // Should be aligned
  EXPECT_EQ(currAddr % 16, 0);

  // Argc = 1
  memcpy(&value, readVirt(process_, currAddr, 8).data(), sizeof(value));
  EXPECT_EQ(value, 1);
  
  currAddr += 8;
  memcpy(&value, readVirt(process_, currAddr, 8).data(), sizeof(value));
  char argvStr[PATH_MAX_LEN];
  strncpy(argvStr, readVirt(process_, value, PATH_MAX_LEN).data(), PATH_MAX_LEN);
  EXPECT_EQ(argvStr, defaultExecutablePath_);

  currAddr += 8;
  memcpy(&value, readVirt(process_, currAddr, 8).data(), sizeof(value));
  EXPECT_EQ(value, NULL);
  
  // Read through envp
  value = 1;
  while (value != 0) {
    memcpy(&value, readVirt(process_, currAddr, 8).data(), sizeof(value));
    currAddr += 8;
  }

  // Check AT_PAGESZ
  currAddr += 8;
  memcpy(&value, readVirt(process_, currAddr, 8).data(), sizeof(value));
  EXPECT_EQ(value, simeng::OS::auxVec::AT_PAGESZ);
  currAddr += 8;
  memcpy(&value, readVirt(process_, currAddr, 8).data(), sizeof(value));
  EXPECT_EQ(value, 65536);

  // Check AT_PHDR
  currAddr += 8;
  memcpy(&value, readVirt(process_, currAddr, 8).data(), sizeof(value));
  EXPECT_EQ(value, simeng::OS::auxVec::AT_PHDR);
  currAddr += 8;
  memcpy(&value, readVirt(process_, currAddr, 8).data(), sizeof(value));
  EXPECT_EQ(value, 0x400040);

  // Check AT_PHENT
  currAddr += 8;
  memcpy(&value, readVirt(process_, currAddr, 8).data(), sizeof(value));
  EXPECT_EQ(value, simeng::OS::auxVec::AT_PHENT);
  currAddr += 8;
  memcpy(&value, readVirt(process_, currAddr, 8).data(), sizeof(value));
  EXPECT_EQ(value, elf.getExecutable()->elf_header.e_phentsize);

  // Check AT_PHNUM
  currAddr += 8;
  memcpy(&value, readVirt(process_, currAddr, 8).data(), sizeof(value));
  EXPECT_EQ(value, simeng::OS::auxVec::AT_PHNUM);
  currAddr += 8;
  memcpy(&value, readVirt(process_, currAddr, 8).data(), sizeof(value));
  EXPECT_EQ(value, elf.getExecutable()->elf_header.e_phnum);

  // Check AT_BASE (0, static binary)
  currAddr += 8;
  memcpy(&value, readVirt(process_, currAddr, 8).data(), sizeof(value));
  EXPECT_EQ(value, simeng::OS::auxVec::AT_BASE);
  currAddr += 8;
  memcpy(&value, readVirt(process_, currAddr, 8).data(), sizeof(value));
  EXPECT_EQ(value, 0);

  // Check AT_ENTRY
  currAddr += 8;
  memcpy(&value, readVirt(process_, currAddr, 8).data(), sizeof(value));
  EXPECT_EQ(value, simeng::OS::auxVec::AT_ENTRY);
  currAddr += 8;
  memcpy(&value, readVirt(process_, currAddr, 8).data(), sizeof(value));
  EXPECT_EQ(value, elf.getExecutable()->elf_header.e_entry);

  // Check AT_NULL
  currAddr += 8;
  memcpy(&value, readVirt(process_, currAddr, 8).data(), sizeof(value));
  EXPECT_EQ(value, simeng::OS::auxVec::AT_NULL);
}

} // namespace