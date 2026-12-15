#include "simeng/OS/Vma.hh"

#include <sys/stat.h>

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>

#include "simeng/OS/Errno.hh"

namespace simeng {
namespace OS {

using namespace linux_errno;

int64_t HostBackedFileMMaps::mapfd(int fd, size_t len, off_t offset,
                                   HostFileMMap& out) {
  if (offset & (PAGE_SIZE - 1) || len == 0) return -LINUX_EINVAL;
  struct stat statbuf;
  if (fstat(fd, &statbuf) < 0) return -LINUX_EBADF;
  // Pipes, sockets, ttys, etc. cannot be mapped
  if (!S_ISREG(statbuf.st_mode)) return -LINUX_ENODEV;

  off_t fstatFileSize = statbuf.st_size;
  // An empty file, or an offset at/after EOF - return an anonymous-like VMA
  // with no file data and no host mapping to clean up.
  // TODO: Linux would give SIGBUS on access to pages beyond EOF.
  if (offset >= fstatFileSize) {
    out = HostFileMMap(fd, nullptr, nullptr, 0, 0, offset);
    return 0;
  }

  uint64_t fileSize = static_cast<uint64_t>(fstatFileSize);

  // Always pass offset 0 as it must be aligned to host page size, which can
  // differ (i.e. MacOS has page size of 16KiB).
  uint64_t effFileMapLen = std::min<uint64_t>(len, fileSize - offset);

  void* filemmap = mmap(NULL, fileSize, PROT_READ, MAP_PRIVATE, fd, 0);
  if (filemmap == MAP_FAILED) return -hostToLinuxErrno(errno);

  void* newPtr = static_cast<char*>(filemmap) + offset;
  out = HostFileMMap(fd, filemmap, newPtr, fileSize, effFileMapLen, offset);
  hostVec_.push_back(out);
  return 0;
}

HostBackedFileMMaps::~HostBackedFileMMaps() {
  for (auto fmap : hostVec_) {
    // Since HostFileMMap contains effective starting address and file length
    // values calculated after applying the offset specified by mmap. We have to
    // be cautious and use origPtr_ and orgiLen_ here to unmap the entire file
    // mapping on host.
    if (munmap(fmap.getOrigPtr(), fmap.getOrigLen()) < 0) {
      std::cerr << "[SimEng:HostBackedFileMMaps] Unable to unmap host backed "
                   "file mmap associated with file "
                   "descriptor: "
                << fmap.getFd() << std::endl;
      std::exit(1);
    }
  }
}

VirtualMemoryArea::VirtualMemoryArea(int prot, int flags, size_t vsize,
                                     HostFileMMap hfmmap)
    : vmSize_(vsize), prot_(prot), flags_(flags), hfmmap_(hfmmap) {
  if (!hfmmap.isEmpty()) {
    filebuf_ = hfmmap.getFaddr();
    fsize_ = hfmmap.getLen();
  }
}

VirtualMemoryArea::VirtualMemoryArea(VirtualMemoryArea* vma)
    : vmEnd_(vma->vmEnd_),
      vmStart_(vma->vmStart_),
      vmSize_(vma->vmSize_),
      prot_(vma->prot_),
      flags_(vma->flags_),
      filebuf_(vma->filebuf_),
      fsize_(vma->fsize_),
      hfmmap_(vma->hfmmap_) {}

bool VirtualMemoryArea::overlaps(uint64_t startAddr, size_t size) {
  uint64_t endAddr = startAddr + size;
  return (endAddr > vmStart_) && (startAddr < vmEnd_);
}

bool VirtualMemoryArea::contains(uint64_t startAddr, size_t size) {
  uint64_t endAddr = startAddr + size;
  return (startAddr >= vmStart_) && (endAddr <= vmEnd_);
}

bool VirtualMemoryArea::contains(uint64_t vaddr) {
  return (vaddr >= vmStart_) && (vaddr < vmEnd_);
}

bool VirtualMemoryArea::containedIn(uint64_t startAddr, size_t size) {
  uint64_t endAddr = startAddr + size;
  return (startAddr <= vmStart_) && (endAddr >= vmEnd_);
}

void VirtualMemoryArea::trimRangeEnd(uint64_t addr) {
  vmSize_ = addr - vmStart_;
  vmEnd_ = addr;
  // We dont host munmap here because the class HostBackedFileMMaps is
  // responsible for managing all host mappings. We only update the file size to
  // the new size only if it is less than the original size before trim.
  if (hasFile()) fsize_ = (fsize_ < vmSize_) ? fsize_ : vmSize_;
}

void VirtualMemoryArea::trimRangeStart(uint64_t addr) {
  if (hasFile()) {
    size_t trimlen = addr - vmStart_;
    if (trimlen >= fsize_) {
      // We dont munmap filebuf_ here because the HostBackedFileMMaps class is
      // responsible for managing all file mappings. If trimLen is greater than
      // fsize_ just update the filebuf_ and fsize_ variables to signify that no
      // file exists.
      filebuf_ = nullptr;
      fsize_ = 0;
    } else {
      // If entire file size is not trimmed, update the filebuf pointer with an
      // offset. Since the start address of the VMA has been changed, the new
      // start address should point to an offsetted position in the file.
      char* ptr = (char*)filebuf_ + trimlen;
      filebuf_ = (void*)ptr;
      fsize_ -= trimlen;
    }
  }
  vmSize_ = vmEnd_ - addr;
  vmStart_ = addr;
}

bool VirtualMemoryArea::hasFile() { return filebuf_ != nullptr && fsize_ != 0; }

void* VirtualMemoryArea::getFileBuf() { return filebuf_; }

size_t VirtualMemoryArea::getFileSize() { return fsize_; }

}  // namespace OS
}  // namespace simeng
