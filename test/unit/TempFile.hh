#pragma once

#include <unistd.h>

#include <filesystem>

/** Creates a uniquely named file with the given contents; deleted on
 * destruction. Safe under ctest -j (no shared paths). */
class TempFile {
 public:
  explicit TempFile(const std::string& contents) {
    std::string tmpl =
        (std::filesystem::temp_directory_path() / "simeng-test-XXXXXX")
            .string();
    int fd = mkstemp(tmpl.data());
    if (fd == -1) std::abort();

    if (write(fd, contents.data(), contents.size()) !=
        static_cast<ssize_t>(contents.size()))
      std::abort();
    close(fd);
    path_ = tmpl;
  }

  ~TempFile() { unlink(path_.c_str()); }

  const std::string& path() const { return path_; }

 private:
  std::string path_;
};