#include <fcntl.h>

#include "../TempFile.hh"
#include "gtest/gtest.h"
#include "simeng/OS/Constants.hh"
#include "simeng/OS/FileDesc.hh"

namespace {

using namespace simeng::OS;

TEST(FileDescArrayTest, InitialisesStandardFileDescriptors) {
  FileDescArray fdArr = FileDescArray();
  auto entry = fdArr.getFDEntry(0);
  ASSERT_EQ(entry.getFilename(), std::string("stdin"));
  entry = fdArr.getFDEntry(1);
  ASSERT_EQ(entry.getFilename(), std::string("stdout"));
  entry = fdArr.getFDEntry(2);
  ASSERT_EQ(entry.getFilename(), std::string("stderr"));
}

TEST(FileDescArrayTest, AllocatesFileDesc) {
  std::string text = "FileDescArrayTestData";
  TempFile tempFile(text);
  std::string fpath = tempFile.path();

  FileDescArray fdArr = FileDescArray();

  int vfd = fdArr.allocateFDEntry(-1, fpath.c_str(), O_RDWR, 0666);
  ASSERT_GE(vfd, 3);

  auto entry = fdArr.getFDEntry(vfd);
  ASSERT_TRUE(entry.isValid());

  char ftext[22];
  memset(ftext, '\0', 22);
  ASSERT_EQ(read(entry.getFd(), ftext, 21), 21);
  ASSERT_EQ(text, std::string(ftext));
}

TEST(FileDescArrayTest, RemovesFileDesc) {
  std::string text = "FileDescArrayTestData";
  TempFile tempFile(text);
  std::string fpath = tempFile.path();

  FileDescArray fdArr = FileDescArray();

  int vfd = fdArr.allocateFDEntry(-1, fpath.c_str(), O_RDWR, 0666);
  ASSERT_GE(vfd, 3);

  auto entry = fdArr.getFDEntry(vfd);
  ASSERT_TRUE(entry.isValid());

  int hfd = entry.getFd();
  ASSERT_NE(fcntl(hfd, F_GETFD), -1);

  ASSERT_EQ(fdArr.removeFDEntry(vfd), 0);
  entry = fdArr.getFDEntry(vfd);
  ASSERT_FALSE(entry.isValid());
  ASSERT_EQ(fcntl(hfd, F_GETFD), -1);
}

TEST(FileDescArrayTest, MissingFile) {
  // Guarantee a unique file does not exist
  std::string file;
  {
    TempFile tempFile("");
    file = tempFile.path();
  }

  FileDescArray fdArr = FileDescArray();
  EXPECT_EQ(fdArr.allocateFDEntry(-1, file.c_str(), O_RDONLY, 0), -2);

  // The failed open must not use up a slot: the next open should still get vfd
  // 3
  TempFile real("FileDescArrayTestData");
  EXPECT_EQ(fdArr.allocateFDEntry(-1, real.path().c_str(), O_RDONLY, 0), 3);
}

TEST(FileDescArrayTest, InvalidVfds) {
  FileDescArray fdArr = FileDescArray();

  // Out of bounds vfds should return an invalid entry
  EXPECT_FALSE(fdArr.getFDEntry(-1).isValid());
  EXPECT_FALSE(fdArr.getFDEntry(MAX_FD_NUM).isValid());

  EXPECT_EQ(fdArr.removeFDEntry(-1), -EBADF);
  EXPECT_EQ(fdArr.removeFDEntry(MAX_FD_NUM), -EBADF);
}

TEST(FileDescArrayTest, RemoveUnusedVfd) {
  FileDescArray fdArr = FileDescArray();
  ASSERT_EQ(fdArr.removeFDEntry(3), -EBADF);
}

TEST(FileDescArrayTest, AllocateReusesVfds) {
  TempFile file1("FileDescArrayTestData1");
  TempFile file2("FileDescArrayTestData2");
  TempFile file3("FileDescArrayTestData3");

  FileDescArray fdArr = FileDescArray();
  int vfd1 = fdArr.allocateFDEntry(-1, file1.path().c_str(), O_RDWR, 0666);
  ASSERT_EQ(vfd1, 3);

  int vfd2 = fdArr.allocateFDEntry(-1, file2.path().c_str(), O_RDWR, 0666);
  ASSERT_EQ(vfd2, 4);

  ASSERT_EQ(fdArr.removeFDEntry(vfd1), 0);

  int vfd3 = fdArr.allocateFDEntry(-1, file3.path().c_str(), O_RDWR, 0666);
  ASSERT_EQ(vfd3, 3);
}

}  // namespace
