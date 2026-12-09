#include "simeng/OS/PageFrameAllocator.hh"

#include <cassert>
#include <iostream>

#include "simeng/OS/Constants.hh"
#include "simeng/util/Math.hh"

namespace simeng {
namespace OS {

PageFrameAllocator::PageFrameAllocator(uint64_t maxSize)
    : maxAllocationSize_(maxSize), sizeLeft_(maxSize) {}

uint64_t PageFrameAllocator::allocate(size_t size) {
  assert(size > 0 && "[SimEng:PageFrameAllocator] Cannot allocate 0 bytes");

  if (size > sizeLeft_ || upAlign(size, PAGE_SIZE) > sizeLeft_) {
    std::cerr
        << "[SimEng:PageFrameAllocator] Cannot allocate more page frames! "
           "Increase the {Memory-Hierarchy:{DRAM:{Size}}} parameter "
           "in the YAML config file used to run the simulation."
        << std::endl;
    std::exit(1);
  }
  size = upAlign(size, PAGE_SIZE);
  uint64_t paddr = nextFreeAddr_;
  sizeLeft_ -= size;
  nextFreeAddr_ += size;
  return paddr;
}

}  // namespace OS
}  // namespace simeng
