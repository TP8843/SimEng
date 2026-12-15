#include <fcntl.h>
#include <unistd.h>

#include <climits>
#include <cstddef>

#include "../TempFile.hh"
#include "gtest/gtest.h"
#include "simeng/OS/Constants.hh"
#include "simeng/OS/Errno.hh"
#include "simeng/OS/Vma.hh"

using namespace simeng::OS;
using namespace simeng::OS::linux_errno;

namespace {

TEST(HostBackedFileMMapsTest, InvalidFd) {
  HostBackedFileMMaps hmap = HostBackedFileMMaps();

  // Get the open-file limit, and set fs to a value outside of the range
  long maxFds = sysconf(_SC_OPEN_MAX);
  if (maxFds <= 0 || maxFds > INT_MAX) GTEST_SKIP() << "No usable fd limit";
  int fd = static_cast<int>(maxFds);

  HostFileMMap out;

  EXPECT_EQ(hmap.mapfd(-1, PAGE_SIZE, 0, out), -LINUX_EBADF);
  EXPECT_EQ(hmap.mapfd(fd, PAGE_SIZE, 0, out), -LINUX_EBADF);
}

TEST(HostBackedFileMMapsTest, OffsetPastEndOfFile) {
  std::string text = "FileDescArrayTestData";
  TempFile file(text);
  std::string fpath = file.path();

  HostBackedFileMMaps hmap = HostBackedFileMMaps();

  int fd = open(fpath.c_str(), O_RDWR);
  ASSERT_NE(fd, -1);

  HostFileMMap out;
  EXPECT_EQ(hmap.mapfd(fd, PAGE_SIZE, PAGE_SIZE, out), 0);
  EXPECT_EQ(out.getLen(), 0);
  EXPECT_EQ(out.getFaddr(), nullptr);

  ASSERT_NE(close(fd), -1);
}

TEST(HostBackedFileMMapsTest, SizeEqualsZero) {
  std::string text = "FileDescArrayTestData";
  TempFile file(text);
  std::string fpath = file.path();

  HostBackedFileMMaps hmap = HostBackedFileMMaps();

  int fd = open(fpath.c_str(), O_RDWR);
  ASSERT_NE(fd, -1);

  HostFileMMap out;
  EXPECT_EQ(hmap.mapfd(fd, 0, 0, out), -LINUX_EINVAL);

  ASSERT_NE(close(fd), -1);
}

TEST(HostBackedFileMMapsTest, ReadHostedFileZeroOffset) {
  std::string text = "FileDescArrayTestData";
  TempFile file(text);
  std::string fpath = file.path();

  HostBackedFileMMaps hmap = HostBackedFileMMaps();

  int fd = open(fpath.c_str(), O_RDWR);
  ASSERT_NE(fd, -1);

  HostFileMMap out;
  EXPECT_EQ(hmap.mapfd(fd, 21, 0, out), 0);
  EXPECT_EQ(out.getLen(), 21);

  char ftext[22];
  memset(ftext, '\0', 22);
  memcpy(ftext, out.getFaddr(), out.getLen());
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

  HostFileMMap out;
  EXPECT_EQ(hmap.mapfd(fd, 21, offset, out), -LINUX_EINVAL);

  ASSERT_NE(close(fd), -1);
}

TEST(HostBackedFileMMapsTest, ReadHostedFileNonZeroOffset) {
  std::string text = std::string(PAGE_SIZE, '1') + std::string(PAGE_SIZE, '2');
  TempFile file(text);
  std::string fpath = file.path();
  HostBackedFileMMaps hmap = HostBackedFileMMaps();

  int fd = open(fpath.c_str(), O_RDWR);
  ASSERT_NE(fd, -1);

  HostFileMMap out;
  EXPECT_EQ(hmap.mapfd(fd, 8, PAGE_SIZE, out), 0);
  EXPECT_EQ(out.getLen(), 8);

  std::string testText = "22222222";
  char ftext[9];
  memset(ftext, '\0', 9);
  memcpy(ftext, out.getFaddr(), out.getLen());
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
          HostFileMMap out;
          if (hmap.mapfd(fd, PAGE_SIZE, 0, out) != 0 || out.getLen() != 0)
            std::exit(2);
        }
        std::exit(0);
      },
      ::testing::ExitedWithCode(0), "");
  close(fd);
}

TEST(HostBackedFileMMapsTest, NonRegularFile) {
  HostBackedFileMMaps hmap = HostBackedFileMMaps();
  int fds[2];
  ASSERT_EQ(pipe(fds), 0);

  HostFileMMap out;
  EXPECT_EQ(hmap.mapfd(fds[0], PAGE_SIZE, 0, out), -LINUX_ENODEV);

  close(fds[0]);
  close(fds[1]);
}

}  // namespace
