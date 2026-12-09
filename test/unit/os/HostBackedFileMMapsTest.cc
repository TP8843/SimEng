#include <fcntl.h>
#include <unistd.h>
#include <climits>

#include "../TempFile.hh"
#include "gtest/gtest.h"
#include "simeng/OS/Constants.hh"
#include "simeng/OS/Vma.hh"

using namespace simeng::OS;

namespace {

TEST(HostBackedFileMMapsTest, ExitOnInvalidFd) {
  HostBackedFileMMaps hmap = HostBackedFileMMaps();

  // Get the open-file limit, and set fs to a value outside of the range
  long maxFds = sysconf(_SC_OPEN_MAX);
  if (maxFds <= 0 || maxFds > INT_MAX) GTEST_SKIP() << "No usable fd limit";
  int fd = static_cast<int>(maxFds);

  EXPECT_EXIT(
      { hmap.mapfd(-1, 0, 0); }, ::testing::ExitedWithCode(1),
      "fstat failed: Cannot create host backed file mmap for file "
      "descriptor - -1");
  EXPECT_EXIT(
      { hmap.mapfd(fd, 0, 0); }, ::testing::ExitedWithCode(1),
      "fstat failed: Cannot create host backed file mmap for file "
      "descriptor - " +
          std::to_string(fd));
}

TEST(HostBackedFileMMapsTest, ExitOnOffsetGreaterThanFileSize) {
  std::string text = "FileDescArrayTestData";
  TempFile file(text);
  std::string fpath = file.path();

  HostBackedFileMMaps hmap = HostBackedFileMMaps();

  int fd = open(fpath.c_str(), O_RDWR);
  ASSERT_NE(fd, -1);

  EXPECT_EXIT(
      { hmap.mapfd(fd, 0, PAGE_SIZE); }, ::testing::ExitedWithCode(1),
      "Tried to create host backed file mmap with offset greater "
      "than file size");

  ASSERT_NE(close(fd), -1);
}

TEST(HostBackedFileMMapsTest, ExitOnSizeEqualsToZero) {
  std::string text = "FileDescArrayTestData";
  TempFile file(text);
  std::string fpath = file.path();

  HostBackedFileMMaps hmap = HostBackedFileMMaps();

  int fd = open(fpath.c_str(), O_RDWR);
  ASSERT_NE(fd, -1);

  std::string errstr =
      "Cannot create host backed file mmap with size 0 for file descriptor: " +
      std::to_string(fd);

  EXPECT_EXIT({ hmap.mapfd(fd, 0, 0); }, ::testing::ExitedWithCode(1), errstr);

  ASSERT_NE(close(fd), -1);
}

TEST(HostBackedFileMMapsTest, ReadHostedFileZeroOffset) {
  std::string text = "FileDescArrayTestData";
  TempFile file(text);
  std::string fpath = file.path();

  HostBackedFileMMaps hmap = HostBackedFileMMaps();

  int fd = open(fpath.c_str(), O_RDWR);
  ASSERT_NE(fd, -1);

  HostFileMMap hfmm = hmap.mapfd(fd, 21, 0);
  EXPECT_EQ(hfmm.getLen(), 21);

  char ftext[22];
  memset(ftext, '\0', 22);
  memcpy(ftext, hfmm.getFaddr(), hfmm.getLen());
  ASSERT_EQ(text, std::string(ftext));

  ASSERT_NE(close(fd), -1);
}

TEST(HostBackedFileMMapsTest, CreateHostedFileWithUnalignedOffset) {
  std::string text = "FileDescArrayTestData";
  TempFile file(text);
  std::string fpath = file.path();

  HostBackedFileMMaps hmap = HostBackedFileMMaps();

  int fd = open(fpath.c_str(), O_RDWR);
  ASSERT_NE(fd, -1);

  uint64_t offset = 20;
  std::string errstr =
      "Failed to create Host backed file mapping. Offset is not aligned "
      "to page size: " +
      std::to_string(offset);

  EXPECT_EXIT(
      { hmap.mapfd(fd, 21, 20); }, ::testing::ExitedWithCode(1), errstr);

  ASSERT_NE(close(fd), -1);
}

TEST(HostBackedFileMMapsTest, ReadHostedFileNonZeroOffset) {
  std::string text = std::string(PAGE_SIZE, '1') + std::string(PAGE_SIZE, '2');
  TempFile file(text);
  std::string fpath = file.path();
  HostBackedFileMMaps hmap = HostBackedFileMMaps();

  int fd = open(fpath.c_str(), O_RDWR);
  ASSERT_NE(fd, -1);

  HostFileMMap hfmm = hmap.mapfd(fd, 8, PAGE_SIZE);
  EXPECT_EQ(hfmm.getLen(), 8);

  std::string testText = "22222222";
  char ftext[9];
  memset(ftext, '\0', 9);
  memcpy(ftext, hfmm.getFaddr(), hfmm.getLen());
  ASSERT_EQ(testText, std::string(ftext));

  ASSERT_NE(close(fd), -1);
}

TEST(HostBackedFileMMapsTest, MapEmptyFile) {
  TempFile file("");
  int fd = open(file.path().c_str(), O_RDONLY);
  ASSERT_GE(fd, 0);

  // Check that SimEng does not crash attempting to unmap empty file
  EXPECT_EXIT(
      {
        {
          HostBackedFileMMaps hmap = HostBackedFileMMaps();
          HostFileMMap m = hmap.mapfd(fd, PAGE_SIZE, 0);
          if (m.getLen() != 0) std::exit(2);
        }
        std::exit(0);
      },
      ::testing::ExitedWithCode(0), "");
  close(fd);
}

}  // namespace
