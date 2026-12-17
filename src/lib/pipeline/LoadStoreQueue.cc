#include "simeng/pipeline/LoadStoreQueue.hh"

#include <array>
#include <cassert>
#include <cstring>
#include <iostream>
#include <list>

#include "simeng/memory/MMU.hh"

namespace simeng {
namespace pipeline {

/** Check whether requests `a` and `b` overlap. */
bool requestsOverlap(memory::MemoryAccessTarget a,
                     memory::MemoryAccessTarget b) {
  // Check whether one region ends before the other begins, implying no overlap,
  // and negate
  return !(a.vaddr + a.size <= b.vaddr || b.vaddr + b.size <= a.vaddr);
}

LoadStoreQueue::LoadStoreQueue(
    unsigned int maxCombinedSpace, std::shared_ptr<memory::MMU> mmu,
    span<PipelineBuffer<std::shared_ptr<Instruction>>> completionSlots,
    std::function<void(span<Register>, span<RegisterValue>)> forwardOperands,
    std::function<void(const std::shared_ptr<Instruction>&)> raiseException)
    : completionSlots_(completionSlots),
      forwardOperands_(forwardOperands),
      raiseException_(raiseException),
      maxCombinedSpace_(maxCombinedSpace),
      combined_(true),
      mmu_(mmu) {}

LoadStoreQueue::LoadStoreQueue(
    unsigned int maxLoadQueueSpace, unsigned int maxStoreQueueSpace,
    std::shared_ptr<memory::MMU> mmu,
    span<PipelineBuffer<std::shared_ptr<Instruction>>> completionSlots,
    std::function<void(span<Register>, span<RegisterValue>)> forwardOperands,
    std::function<void(const std::shared_ptr<Instruction>&)> raiseException)
    : completionSlots_(completionSlots),
      forwardOperands_(forwardOperands),
      raiseException_(raiseException),
      maxLoadQueueSpace_(maxLoadQueueSpace),
      maxStoreQueueSpace_(maxStoreQueueSpace),
      combined_(false),
      mmu_(mmu) {}

unsigned int LoadStoreQueue::getLoadQueueSpace() const {
  if (combined_) {
    return getCombinedSpace();
  } else {
    return getLoadQueueSplitSpace();
  }
}
unsigned int LoadStoreQueue::getStoreQueueSpace() const {
  if (combined_) {
    return getCombinedSpace();
  } else {
    return getStoreQueueSplitSpace();
  }
}
unsigned int LoadStoreQueue::getTotalSpace() const {
  if (combined_) {
    return getCombinedSpace();
  } else {
    return getLoadQueueSplitSpace() + getStoreQueueSplitSpace();
  }
}

unsigned int LoadStoreQueue::getLoadQueueSplitSpace() const {
  return maxLoadQueueSpace_ - loadQueue_.size();
}
unsigned int LoadStoreQueue::getStoreQueueSplitSpace() const {
  // Count pending writes against the overall store queue
  // space. This avoids allowing unbounded pending writes if
  // the MMU is refusing all requests.
  return maxStoreQueueSpace_ - storeQueue_.size() - pendingWrites_.size();
}
unsigned int LoadStoreQueue::getCombinedSpace() const {
  // Count pending writes against the overall queue
  // space. This avoids allowing unbounded pending writes if
  // the MMU is refusing all requests.
  return maxCombinedSpace_ - loadQueue_.size() - storeQueue_.size() -
         pendingWrites_.size();
}

void LoadStoreQueue::addLoad(const std::shared_ptr<Instruction>& insn) {
  loadQueue_.push_back(insn);
}
void LoadStoreQueue::addStore(const std::shared_ptr<Instruction>& insn) {
  storeQueue_.push_back({insn, {}});
}

void LoadStoreQueue::startLoad(const std::shared_ptr<Instruction>& insn) {
  const auto& ld_addresses = insn->getGeneratedAddresses();
  if (ld_addresses.size() == 0) {
    // Early execution if not addresses need to be accessed
    insn->execute();

    if (insn->exceptionEncountered()) {
      // Exception; don't pass insn to completedLoads_
      raiseException_(insn);
      return;
    }

    completedLoads_.push(insn);
  } else {
    // Store load addresses temporarily so that conflictions are
    // only registered once on most recent (program order) store
    std::list<simeng::memory::MemoryAccessTarget> temp_load_addr(
        ld_addresses.begin(), ld_addresses.end());

    // Detect reordering conflicts
    uint16_t pendingForwards = 0;
    if (storeQueue_.size() > 0) {
      uint64_t seqId = insn->getSequenceId();
      for (auto itSt = storeQueue_.rbegin(); itSt != storeQueue_.rend();
           itSt++) {
        const auto& store = itSt->first;
        // If entry is earlier in the program order than load, detect conflicts
        if (store->getSequenceId() < seqId) {
          const auto& str_addresses = store->getGeneratedAddresses();
          // Iterate over possible matches between store and load addresses
          for (const auto& str : str_addresses) {
            auto itLd = temp_load_addr.begin();
            while (itLd != temp_load_addr.end()) {
              // If conflict exists, register in conflictionMap_ and delay
              // load request(s) until conflicting store retires
              if (itLd->vaddr == str.vaddr) {
                // Load access size must be no larger than the store access size
                // to ensure all data is encapsulated in the later forwarding
                if (itLd->size <= str.size) {
                  conflictionMap_[store->getSequenceId()][str.vaddr]
                      .push_back({insn, itLd->size});
                  pendingForwards++;
                }
                // Remove from temporary vector so the confliction can't be
                // registered again
                itLd = temp_load_addr.erase(itLd);
              } else {
                itLd++;
              }
            }
          }
        }
      }
    }

    uint64_t readyTick = tickCounter_ + insn->getLSQLatency();
    if (pendingForwards == 0) {
      requestLoadQueue_[readyTick].push_back(insn);
    } else {
      loadsAwaitingForwards_[insn->getSequenceId()] = {insn, readyTick,
                                                       pendingForwards};
    }

    // Register active load
    requestedLoads_.emplace(insn->getSequenceId(), insn);
  }
}

void LoadStoreQueue::supplyStoreData(const std::shared_ptr<Instruction>& insn) {
  if (!insn->isStoreData()) return;
  // Get identifier values
  const uint64_t macroOpNum = insn->getInstructionId();
  const int microOpNum = insn->getMicroOpIndex();

  // Get data
  span<const simeng::RegisterValue> data = insn->getData();

  // Find storeQueue_ entry which is linked to the store data operation
  auto itSt = storeQueue_.begin();
  while (itSt != storeQueue_.end()) {
    auto& entry = itSt->first;
    // Pair entry and incoming store data operation with macroOp identifier and
    // microOp index value pre-determined in microDecoder
    if (entry->getInstructionId() == macroOpNum &&
        entry->getMicroOpIndex() == microOpNum) {
      // Supply data to be stored by operations.
      // Copy data to ensure it remains valid.
      itSt->second.assign(data.begin(), data.end());
      break;
    } else {
      itSt++;
    }
  }
}

bool LoadStoreQueue::commitStore(const std::shared_ptr<Instruction>& uop) {
  assert(storeQueue_.size() > 0 &&
         "Attempted to commit a store from an empty queue");
  assert(storeQueue_.front().first->getSequenceId() == uop->getSequenceId() &&
         "Attempted to commit a store that wasn't present at the front of the "
         "store queue");

  const auto& addresses = uop->getGeneratedAddresses();

  if (addresses.size() == 0) {
    storeQueue_.pop_front();
    return false;
  }

  pendingWrites_.push_back({uop, std::move(storeQueue_.front().second)});
  auto& data = pendingWrites_.back().second;

  // Check all loads that have requested memory
  violatingLoad_ = nullptr;
  for (const auto& load : requestedLoads_) {
    // Skip loads that are younger than the oldest violating load
    if (violatingLoad_ &&
        load.second->getSequenceId() > violatingLoad_->getSequenceId())
      continue;

    // Same uop (load-store)
    if (load.second->getSequenceId() == uop->getSequenceId()) continue;

    // Has this load already read memory, or is its read in flight?
    const bool readStarted = load.second->hasExecuted() ||
                             std::find(sentLoads_.begin(), sentLoads_.end(),
                                       load.second) != sentLoads_.end();

    const auto& loadedAddresses = load.second->getGeneratedAddresses();
    for (const auto& storeReq : addresses) {
      for (size_t j = 0; j < loadedAddresses.size(); j++) {
        // Check for overlapping requests, and flush if discovered
        if (!requestsOverlap(storeReq, loadedAddresses[j])) continue;
        if (readStarted || load.second->hasData(j))
          violatingLoad_ = load.second;
      }
    }
  }

  // Resolve any conflicts caused by this store instruction
  const auto& itSt = conflictionMap_.find(uop->getSequenceId());
  if (itSt != conflictionMap_.end()) {
    for (size_t i = 0; i < addresses.size(); i++) {
      const auto& itAddr = itSt->second.find(addresses[i].vaddr);
      if (itAddr != itSt->second.end()) {
        for (const auto& pair : itAddr->second) {
          const auto& load = pair.first;
          load->supplyData(addresses[i].vaddr,
                           data[i].zeroExtend(
                               std::min(pair.second, (uint16_t)data[i].size()),
                               pair.second));

          auto itW = loadsAwaitingForwards_.find(load->getSequenceId());
          if (itW == loadsAwaitingForwards_.end()) continue;
          if (--itW->second.pendingForwards > 0) continue;

          // All forwards have arrived
          uint64_t readyTick = itW->second.readyTick;
          loadsAwaitingForwards_.erase(itW);
          if (load->hasAllData()) {
            // Fully forwarded: complete it here
            load->execute();
            if (load->exceptionEncountered()) {
              raiseException_(load);
            } else {
              if (load->isStoreData()) supplyStoreData(load);
              completedLoads_.push(load);
            }
          } else {
            // Request the remaining targets; requestRead skips the forwarded
            // ones
            requestLoadQueue_[std::max(readyTick, tickCounter_)].push_back(
                load);
          }
        }
      }
    }
    conflictionMap_.erase(itSt);
  }

  storeQueue_.pop_front();

  return violatingLoad_ != nullptr;
}

void LoadStoreQueue::commitLoad(const std::shared_ptr<Instruction>& uop) {
  assert(loadQueue_.size() > 0 &&
         "Attempted to commit a load from an empty queue");
  assert(loadQueue_.front()->getSequenceId() == uop->getSequenceId() &&
         "Attempted to commit a load that wasn't present at the front of the "
         "load queue");

  auto it = loadQueue_.begin();
  while (it != loadQueue_.end()) {
    const auto& entry = *it;
    if (entry->isLoad()) {
      requestedLoads_.erase(entry->getSequenceId());
      it = loadQueue_.erase(it);
      break;
    } else {
      it++;
    }
  }
}

void LoadStoreQueue::purgeFlushed() {
  // Remove flushed violating load
  if (violatingLoad_ && violatingLoad_->isFlushed()) violatingLoad_ = nullptr;
  
  // Remove flushed loads from load queue
  auto itLd = loadQueue_.begin();
  while (itLd != loadQueue_.end()) {
    const auto& entry = *itLd;
    if (entry->isFlushed()) {
      requestedLoads_.erase(entry->getSequenceId());
      itLd = loadQueue_.erase(itLd);
    } else {
      itLd++;
    }
  }

  // Remove flushed stores from store queue and confliction queue if an entry
  // exists
  auto itSt = storeQueue_.begin();
  while (itSt != storeQueue_.end()) {
    const auto& entry = itSt->first;
    if (entry->isFlushed()) {
      conflictionMap_.erase(entry->getSequenceId());
      itSt = storeQueue_.erase(itSt);
    } else {
      itSt++;
    }
  }

  // Remove flushed loads from confliction queue
  for (auto itCnflct = conflictionMap_.begin();
       itCnflct != conflictionMap_.end();) {
    auto& addrMap = itCnflct->second;
    for (auto itAddr = addrMap.begin(); itAddr != addrMap.end();) {
      auto& loads = itAddr->second;
      loads.erase(std::remove_if(loads.begin(), loads.end(),
                                 [](const auto& pair) {
                                   return pair.first->isFlushed();
                                 }),
                  loads.end());
      itAddr = loads.empty() ? addrMap.erase(itAddr) : std::next(itAddr);
    }
    itCnflct = addrMap.empty() ? conflictionMap_.erase(itCnflct)
                               : std::next(itCnflct);
  }

  // Remove flushed loads and stores from request queues
  auto itLdReq = requestLoadQueue_.begin();
  while (itLdReq != requestLoadQueue_.end()) {
    auto itInsn = itLdReq->second.begin();
    while (itInsn != itLdReq->second.end()) {
      if ((*itInsn)->isFlushed()) {
        itInsn = itLdReq->second.erase(itInsn);
      } else {
        itInsn++;
      }
    }
    if (itLdReq->second.size() == 0) {
      itLdReq = requestLoadQueue_.erase(itLdReq);
    } else {
      itLdReq++;
    }
  }

  auto it = sentLoads_.begin();
  while (it != sentLoads_.end()) {
    if ((*it)->isFlushed()) {
      it = sentLoads_.erase(it);
    } else {
      ++it;
    }
  }

  for (auto itW = loadsAwaitingForwards_.begin();
       itW != loadsAwaitingForwards_.end();) {
    if (itW->second.insn->isFlushed())
      itW = loadsAwaitingForwards_.erase(itW);
    else
      ++itW;
  }
}

void LoadStoreQueue::tick() {
  tickCounter_++;

  while (!pendingWrites_.empty()) {
    auto& write = pendingWrites_.front();
    // Waiting for a page-table walk: calling requestWrite again would
    // re-register the uop in the MMU's pendingInsnRequests_
    if (write.first->getPendingTranslation() == memory::pendingState::WAITING)
      break;
    if (mmu_->requestWrite(write.first,
                           {write.second.data(), write.second.size()}) !=
        memory::requestSuccess::SUCCESS)
      break;
    pendingWrites_.pop_front();
  }

  // No new loads are sent while writes are pending (stand-in for a store
  // buffer: A load can't overtake an older store to memory.)
  if (pendingWrites_.empty()) {
    // Send loads whose LSQ latency has elapsed
    bool stop = false;
    for (auto itTick = requestLoadQueue_.begin();
         !stop && itTick != requestLoadQueue_.end() &&
         itTick->first <= tickCounter_;) {
      auto& loads = itTick->second;
      for (auto it = loads.begin(); it != loads.end();) {
        const auto& load = *it;

        // Waiting for a page table walk; retried once it completes
        if (load->getPendingTranslation() == memory::pendingState::WAITING) {
          ++it;
          continue;
        }

        auto result = mmu_->requestRead(load);
        if (result == memory::requestSuccess::SUCCESS) {
          sentLoads_.push_back(load);
          it = loads.erase(it);
        } else if (result == memory::requestSuccess::TRANSLATION) {
          ++it;  // now WAITING; try loads behind it
        } else {
          // LIMIT or CACHE_MSHR; no more loads this tick
          stop = true;
          break;
        }
      }
      if (loads.empty()) {
        itTick = requestLoadQueue_.erase(itTick);
      } else {
        ++itTick;
      }
    }
  }

  // Replaces the getCompletedReads() loop: the MMU supplies data into the uop
  for (auto it = sentLoads_.begin(); it != sentLoads_.end();) {
    const auto& load = *it;
    if (!load->hasAllData()) {
      ++it;
      continue;
    }
    load->execute();
    if (load->exceptionEncountered())
      raiseException_(load);
    else {
      if (load->isStoreData()) supplyStoreData(load);
      completedLoads_.push(load);
    }
    it = sentLoads_.erase(it);
  }

  // Pop from the front of the completed loads queue and send to writeback
  size_t count = 0;
  while (completedLoads_.size() > 0 && count < completionSlots_.size()) {
    const auto& insn = completedLoads_.front();

    // Don't process load instruction if it has been flushed
    if (insn->isFlushed()) {
      completedLoads_.pop();
      continue;
    }

    // Forward the results
    forwardOperands_(insn->getDestinationRegisters(), insn->getResults());

    completionSlots_[count].getTailSlots()[0] = std::move(insn);

    completedLoads_.pop();

    count++;
  }
}

std::shared_ptr<Instruction> LoadStoreQueue::getViolatingLoad() const {
  return violatingLoad_;
}

bool LoadStoreQueue::hasPendingWrites() const {
  return !pendingWrites_.empty();
}

bool LoadStoreQueue::isCombined() const { return combined_; }

}  // namespace pipeline
}  // namespace simeng
