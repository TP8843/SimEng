#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>

#include "ConfigInit.hh"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "simeng/Elf.hh"
#include "simeng/version.hh"

namespace simeng {

/** Known values for the statically linked AArch64 executable
 * test/unit/data/stream-aarch64.elf, taken from `llvm-readelf -h -l`.
 * TODO: Add tests for dynamically linked executables. */
class ElfTest : public testing::Test {
 protected:
  // Elf checks the binary against the configured ISA, so set it here rather
  // than relying on the config an earlier test left behind
  ConfigInit configInit = ConfigInit(config::ISA::AArch64, "");

  const std::string knownElfFilePath =
      SIMENG_SOURCE_DIR "/test/unit/data/stream-aarch64.elf";

  // ELF header
  const uint64_t known_entryPoint = 0x402DB8;
  const uint64_t known_e_phoff = 0x40;
  const uint16_t known_e_phentsize = 56;
  const uint16_t known_e_phnum = 6;

  /** The expected values of a PT_LOAD program header. */
  struct KnownLoadSegment {
    uint64_t offset;
    uint64_t vaddr;
    uint64_t filesz;
    uint64_t memsz;
  };

  // Of the six program headers (2x LOAD, NOTE, TLS, GNU_STACK, GNU_RELRO),
  // only the two PT_LOAD segments should be retained
  const std::vector<KnownLoadSegment> knownLoadSegments = {
      {0x0, 0x400000, 0xA9357, 0xA9357},
      {0xACFE0, 0x4BCFE0, 0x5438, 0x11980}};
};

// Test that the ELF header of a valid, statically linked executable is parsed
// correctly
TEST_F(ElfTest, validElf_header) {
  Elf elf(knownElfFilePath);

  std::shared_ptr<Elf_Binary> exe = elf.getExecutable();
  ASSERT_NE(exe, nullptr);
  const Elf64_Ehdr& ehdr = exe->elf_header;

  // ELF magic: 0x7F 'E' 'L' 'F'
  EXPECT_EQ(ehdr.e_ident[0], 0x7F);
  EXPECT_EQ(ehdr.e_ident[1], 'E');
  EXPECT_EQ(ehdr.e_ident[2], 'L');
  EXPECT_EQ(ehdr.e_ident[3], 'F');
  EXPECT_EQ(ehdr.e_ident[EI_CLASS],
            static_cast<char>(ElfBitFormat::Format64));
  EXPECT_EQ(ehdr.e_machine,
            static_cast<uint16_t>(SupportedArchs::EM_AARCH64));

  EXPECT_EQ(ehdr.e_entry, known_entryPoint);
  EXPECT_EQ(ehdr.e_phoff, known_e_phoff);
  EXPECT_EQ(ehdr.e_phentsize, known_e_phentsize);
  EXPECT_EQ(ehdr.e_phnum, known_e_phnum);
}

// Test that only the PT_LOAD program headers of a valid executable are
// retained, with the correct values
TEST_F(ElfTest, validElf_loadableSegments) {
  Elf elf(knownElfFilePath);

  std::shared_ptr<Elf_Binary> exe = elf.getExecutable();
  ASSERT_NE(exe, nullptr);
  const std::vector<Elf64_Phdr>& phdrs = exe->loadable_phdrs;

  ASSERT_EQ(phdrs.size(), knownLoadSegments.size());
  for (size_t i = 0; i < phdrs.size(); i++) {
    SCOPED_TRACE("Loadable segment " + std::to_string(i));
    EXPECT_EQ(phdrs[i].p_type, static_cast<uint32_t>(PT_LOAD));
    EXPECT_EQ(phdrs[i].p_offset, knownLoadSegments[i].offset);
    EXPECT_EQ(phdrs[i].p_vaddr, knownLoadSegments[i].vaddr);
    EXPECT_EQ(phdrs[i].p_filesz, knownLoadSegments[i].filesz);
    EXPECT_EQ(phdrs[i].p_memsz, knownLoadSegments[i].memsz);
    // The segment's file contents (not its zero-filled .bss) are read in
    EXPECT_EQ(phdrs[i].data.size(), knownLoadSegments[i].filesz);
  }
}

// Test that each segment's contents are read from the correct file offset
TEST_F(ElfTest, validElf_segmentData) {
  Elf elf(knownElfFilePath);
  const std::vector<Elf64_Phdr>& phdrs =
      elf.getExecutable()->loadable_phdrs;
  ASSERT_EQ(phdrs.size(), knownLoadSegments.size());

  // Compare each segment's data against the bytes at its offset in the file
  std::ifstream file(knownElfFilePath, std::ios::binary);
  ASSERT_TRUE(file.is_open());
  for (size_t i = 0; i < phdrs.size(); i++) {
    SCOPED_TRACE("Loadable segment " + std::to_string(i));
    std::vector<char> expected(phdrs[i].p_filesz);
    file.seekg(phdrs[i].p_offset);
    file.read(expected.data(), expected.size());
    ASSERT_TRUE(file.good());
    EXPECT_EQ(phdrs[i].data, expected);
  }

  // The first segment starts at file offset 0, so begins with the ELF magic
  ASSERT_GE(phdrs[0].data.size(), 4u);
  EXPECT_EQ(std::memcmp(phdrs[0].data.data(), "\x7F" "ELF", 4), 0);
}

// Test that a statically linked executable isn't treated as dynamic
TEST_F(ElfTest, validElf_notDynamic) {
  Elf elf(knownElfFilePath);
  EXPECT_FALSE(elf.isDynamic());
  EXPECT_EQ(elf.getInterpreter(), nullptr);
}

// Invalid ELF files cause SimEng to exit, so are tested with death tests. Test
// suites ending in "DeathTest" are run before all other tests.
using ElfDeathTest = ElfTest;

// Test that a file which doesn't exist can't be loaded
TEST_F(ElfDeathTest, missingFile) {
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  EXPECT_EXIT(
      { Elf elf(SIMENG_SOURCE_DIR "/test/bogus_file_path___--__--__"); },
      testing::ExitedWithCode(1),
      "\\[SimEng:Elf\\] Could not open file at pathname");
}

// Test that a file which isn't an ELF file can't be loaded
TEST_F(ElfDeathTest, nonElf) {
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  EXPECT_EXIT({ Elf elf(SIMENG_SOURCE_DIR "/test/unit/ElfTest.cc"); },
              testing::ExitedWithCode(1),
              "\\[SimEng:Elf\\] Elf magic does not match");
}

// Test that a 32-bit ELF file can't be loaded
TEST_F(ElfDeathTest, format32Elf) {
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  EXPECT_EXIT(
      { Elf elf(SIMENG_SOURCE_DIR "/test/unit/data/stream.rv32ima.elf"); },
      testing::ExitedWithCode(1),
      "\\[SimEng:Elf\\] Only 64-bit ELF files are supported");
}

// Test that an ELF file for an unsupported architecture can't be loaded
TEST_F(ElfDeathTest, unsupportedArchitecture) {
  // Create a copy of the known AArch64 executable with its e_machine field
  // (a little-endian uint16_t at byte offset 18) set to EM_X86_64 (62)
  std::ifstream in(knownElfFilePath, std::ios::binary);
  ASSERT_TRUE(in.is_open());
  std::vector<char> bytes((std::istreambuf_iterator<char>(in)),
                          std::istreambuf_iterator<char>());
  ASSERT_GT(bytes.size(), 20u);
  bytes[18] = 62;
  bytes[19] = 0;

  const std::string patchedPath =
      testing::TempDir() + "simeng_elftest_x86_64.elf";
  {
    std::ofstream out(patchedPath, std::ios::binary);
    ASSERT_TRUE(out.is_open());
    out.write(bytes.data(), bytes.size());
  }

  GTEST_FLAG_SET(death_test_style, "threadsafe");
  EXPECT_EXIT({ Elf elf(patchedPath); }, testing::ExitedWithCode(1),
              "\\[SimEng:Elf\\] Architecture of Elf file at path: .* not "
              "supported");

  std::remove(patchedPath.c_str());
}

}  // namespace simeng
