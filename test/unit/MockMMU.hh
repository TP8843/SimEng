#pragma once

#include "gmock/gmock.h"
#include "simeng/memory/MMU.hh"

namespace simeng {

/** Mock implementation of the instruction-fetch side of memory::MMU. The
 * SimInfo config must be initialised before construction, as the MMU base
 * class reads it. */
class MockMMU : public memory::MMU {
 public:
  MockMMU()
      : memory::MMU([](uint64_t vaddr, uint64_t, bool) { return vaddr; },
                    []() {}) {}

  MOCK_METHOD1(requestInstrRead, void(const memory::MemoryAccessTarget&));

  MOCK_METHOD1(requestRead,
               memory::requestSuccess(const std::shared_ptr<Instruction>&));
  MOCK_METHOD2(requestWrite,
               memory::requestSuccess(const std::shared_ptr<Instruction>&,
                                      span<const RegisterValue>));

  MOCK_CONST_METHOD0(getCompletedInstrReads,
                     const span<memory::MemoryReadResult>());

  MOCK_METHOD0(clearCompletedIntrReads, void());
};

}  // namespace simeng
