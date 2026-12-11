#include "simeng/memory/MMU.hh"

#include <algorithm>
#include <cstdint>
#include <memory>

namespace simeng {
namespace memory {

MMU::MMU(VAddrTranslator fn, std::function<void()> signalPFQClear)
    : cacheLineWidth_(config::SimInfo::getValue<uint64_t>(
          config::SimInfo::getConfig()["Memory-Hierarchy"]
                                      ["Cache-Line-Width"])),
      translate_(fn),
      signalPFQClear_(signalPFQClear) {
  // Initialise Memory bandwidth and request limits
  // TODO: replace with cleaner solution in the ModelConfig itself
  ryml::ConstNodeRef config = config::SimInfo::getConfig();
  if (config::SimInfo::getValue<std::string>(
          config["Core"]["Simulation-Mode"]) != "emulation") {
    loadBandwidth_ = config::SimInfo::getValue<uint16_t>(
        config["LSQ-L1-Interface"]["Load-Bandwidth"]);
    storeBandwidth_ = config::SimInfo::getValue<uint16_t>(
        config["LSQ-L1-Interface"]["Store-Bandwidth"]);
    requestLimit_ = config::SimInfo::getValue<uint16_t>(
        config["LSQ-L1-Interface"]["Permitted-Requests-Per-Cycle"]);
    packetLimit_ = config::SimInfo::getValue<uint16_t>(
        config["LSQ-L1-Interface"]["Permitted-Packets-Per-Cycle"]);
    loadRequestLimit_ = config::SimInfo::getValue<uint16_t>(
        config["LSQ-L1-Interface"]["Permitted-Loads-Per-Cycle"]);
    storeRequestLimit_ = config::SimInfo::getValue<uint16_t>(
        config["LSQ-L1-Interface"]["Permitted-Stores-Per-Cycle"]);
    exclusiveRequests_ = config::SimInfo::getValue<bool>(
        config["LSQ-L1-Interface"]["Exclusive"]);
  } else {
    // If core model is emulation, remove all bandwidth and request limits. This
    // ensures single cycle processing of each instruction.
    loadBandwidth_ = UINT16_MAX;
    storeBandwidth_ = UINT16_MAX;
    requestLimit_ = UINT16_MAX;
    loadRequestLimit_ = UINT16_MAX;
    storeRequestLimit_ = UINT16_MAX;
    packetLimit_ = UINT16_MAX;
    exclusiveRequests_ = true;
  }
}

void MMU::tick() {
  ticks_++;
  numReqsInCycle_ = prfsInCycle;
  prfsInCycle = 0;
  bandwidthUsed_ = prfBandwith;
  prfBandwith = 0;

  if (numInFlightRequestsTally_.find(inFlightRequests_.size()) ==
      numInFlightRequestsTally_.end())
    numInFlightRequestsTally_[inFlightRequests_.size()] = 0;
  numInFlightRequestsTally_[inFlightRequests_.size()]++;

  if (print_) {
    std::cerr << "[SimEng] -----------------------------" << std::endl;
    std::cerr << "[SimEng]\tCache MSHRs: " << totalActiveMSHRs_ << std::endl;
    std::cerr << "[SimEng]\tInFlight MMU: " << inFlightRequests_.size()
              << std::endl;
    uint64_t numRead = 0;
    uint64_t numStoreAddr = 0;
    uint64_t numStoreData = 0;
    for (auto& entry : inFlightRequests_) {
      if (entry->insn_ == nullptr) {
        numStoreData++;
      } else if (entry->insn_->isStoreAddress()) {
        numStoreAddr++;
      } else {
        numRead++;
      }
    }
    std::cerr << "[SimEng]\t\tReads: " << numRead << std::endl;
    std::cerr << "[SimEng]\t\tStore Addrs: " << numStoreAddr << std::endl;
    std::cerr << "[SimEng]\t\tStore Datas: " << numStoreData << std::endl;
  }

  /** NOTE: The number of instructions present in each of the load / store
   * vectors is limited inside the `requestRead()` and `requestWrite()`
   * functions when we add to these vectors.
   * - Total instructions across loads and stores will equal (at most) to
   *   requestLimit_.
   * - Total loads will not exceed loadRequestLimit_.
   * - Total stores will not exceed storeRequestLimit_.
   * - If exclusiveRequests_ == true, then there will only be stores or
   * loads at any one time. */
  if (exclusiveRequests_) {
    // If exclusive access, see which access type has available
    // instructions.
    bool isStore = loadsStores_[STR].size() != 0;
    processRequests(isStore);
  } else {
    // Process Stores first (same as LSQ)
    processRequests(STR);
    processRequests(LD);
  }
}

void MMU::processRequests(uint8_t type) {
  uint64_t bandwidthLimit = 128;
  if (type == LD)
    bandwidthLimit = loadBandwidth_;
  else if (type == STR)
    bandwidthLimit = storeBandwidth_;

  auto memPkts = loadsStores_[type].begin();
  while (memPkts != loadsStores_[type].end()) {
    // Process as many requests as possible within bandwidth limit
    auto pkt = memPkts->begin();
    while (pkt != memPkts->end()) {
      // If packet is untimed, skip any limit checking
      if ((*pkt)->isUntimed()) {
        issueRequest(std::move(*pkt));
        pkt = memPkts->erase(pkt);
      } else {
        // Check that sending this packet won't exceed bandwidth
        if ((bandwidthUsed_ + (*pkt)->size_) <= bandwidthLimit) {
          bandwidthUsed_ += (*pkt)->size_;

          if (numReqsInCycle_ >= packetLimit_) return;

          issueRequest(std::move(*pkt));
          pkt = memPkts->erase(pkt);
        } else {
          // Bandwidth will be exceeded. Stop sending instruction packets
          if ((*pkt)->size_ > bandwidthLimit) {
            std::cerr << "[SimEng:MMU] Bandwidth exceeded on ";
            if (type == LD)
              std::cerr << "load";
            else if (type == STR)
              std::cerr << "store";
            std::cerr << " - " << (*pkt)->insnSeqId_ << " - " << (*pkt)->size_
                      << std::endl;
          }
          return;
        }
      }
    }
    memPkts = loadsStores_[type].erase(memPkts);
  }
}

requestSuccess MMU::requestRead(const std::shared_ptr<Instruction>& uop) {
  uint64_t seqId = uop->getSequenceId();
  if (uop->hasAllData()) return requestSuccess::SUCCESS;
  // Check if space for instruction
  // If exclusive then no loads permitted if store still being processed
  if (exclusiveRequests_ && (loadsStores_[STR].size() != 0))
    return requestSuccess::LIMIT;
  // Check total limit isn't met if not exclusive
  if (!exclusiveRequests_ &&
      (loadsStores_[LD].size() + loadsStores_[STR].size() >= requestLimit_)) {
    return requestSuccess::LIMIT;
  }
  // Check space left for a load
  if (loadsStores_[LD].size() >= loadRequestLimit_) {
    std::cerr << "\t\tTotal load bandwidth reached" << std::endl;
    return requestSuccess::LIMIT;
  }

  if (totalActiveMSHRs_ >= miBufferSize_) {
    numCacheMSHRBlocks_++;
    return requestSuccess::CACHE_MSHR;
  }

  const auto& targets = uop->getGeneratedAddresses();
  if (uop->getPendingTranslation() != pendingState::COMPLETE) {
    for (const auto& tgt : targets) {
      uint64_t paddr = translate_(tgt.vaddr, tid_, false);
      if (simeng::OS::masks::faults::getFaultCode(paddr) ==
          simeng::OS::masks::faults::pagetable::PENDING) {
        uop->setPendingTranslation(pendingState::WAITING);
        pendingInsnRequests_[downAlign(tgt.vaddr,
                                       simeng::OS::defaults::PAGE_SIZE)]
            .push_back(uop);
        return requestSuccess::TRANSLATION;
      }
    }
    uop->setPendingTranslation(pendingState::COMPLETE);
  }

  loadsStores_[LD].push_back({});

  reqIds_++;

  // Initialise space
  std::vector<std::unique_ptr<MemPacket>>& memPkts = loadsStores_[LD].back();

  // Create new inflight request
  std::shared_ptr<reqEntry> newReq =
      std::make_shared<reqEntry>(reqIds_, 0, uop);
  inFlightRequests_.push_back(newReq);

  // Generate requests
  uint16_t orderId = 0;
  for (size_t i = 0; i < targets.size(); i++) {
    if (!uop->hasData(i)) {
      createReadMemPackets(targets[i], memPkts, reqIds_, orderId);
      orderId++;
    }
  }
  // Set MemPackets to be atomic if uop is an atomic operation
  if (uop->isLoadReserved()) {
    for (size_t i = 0; i < memPkts.size(); i++) {
      memPkts[i]->markAsAtomic();
    }
  }

  // Record total number of requests
  uint16_t totalReqs = static_cast<uint16_t>(memPkts.size());
  inFlightRequests_.back()->totalPacketsRemaining_ = totalReqs;

  uop->setCycleMemSent(ticks_);

  // Match or create MSHR for CLs accessed
  for (size_t i = 0; i < memPkts.size(); i++) {
    uint64_t cl = downAlign(memPkts[i]->vaddr_, cacheLineWidth_);
    if (l1MSHRs_.find(cl) == l1MSHRs_.end()) {
      l1MSHRs_[cl] = {false, {}, 0, ticks_};
    }

    if (l1MSHRs_.at(cl).associatedRequests_.size() == 0 &&
        l1MSHRs_.at(cl).lastInteraction_ + 1000 < ticks_) {
      l1MSHRs_.at(cl) = {false, {}, 0, ticks_};
    }

    // Update mshr counts if entry has missed
    if (l1MSHRs_.at(cl).hasMissed_) {
      totalActiveMSHRs_ += (l1MSHRs_.at(cl).associatedRequests_.size())
                               ? 1
                               : 1 + l1MSHRs_.at(cl).assocPRFs_;
    }
    l1MSHRs_.at(cl).associatedRequests_.push_back(newReq);
    l1MSHRs_.at(cl).lastInteraction_ = ticks_;
  }

  if (print_)
    std::cerr << "[SimEng]\t\tLoad " << std::hex << seqId << std::dec << "("
              << std::hex << reqIds_ << std::dec << ") with " << totalReqs
              << " reqs" << std::endl;
  return requestSuccess::SUCCESS;
}

requestSuccess MMU::requestPrefetch(uint64_t vAddr, uint32_t size) {
  requestSuccess retSucc = requestSuccess::SUCCESS;
  return retSucc;
}

requestSuccess MMU::requestWrite(const std::shared_ptr<Instruction>& uop,
                                 span<const RegisterValue> data) {
  // Check if space for instruction
  // If exclusive then no stores permitted if load still being processed
  if (exclusiveRequests_ && (loadsStores_[LD].size() != 0))
    return requestSuccess::LIMIT;
  // Check total limit isn't met if not exclusive
  if (!exclusiveRequests_ &&
      (loadsStores_[LD].size() + loadsStores_[STR].size() >= requestLimit_))
    return requestSuccess::LIMIT;
  // Check space left for a store
  if (loadsStores_[STR].size() >= storeRequestLimit_)
    return requestSuccess::LIMIT;

  if (totalActiveMSHRs_ >= miBufferSize_) {
    numCacheMSHRBlocks_++;
    return requestSuccess::CACHE_MSHR;
  }

  const auto& targets = uop->getGeneratedAddresses();
  if (uop->getPendingTranslation() != pendingState::COMPLETE) {
    for (const auto& tgt : targets) {
      uint64_t paddr = translate_(tgt.vaddr, tid_, false);
      if (simeng::OS::masks::faults::getFaultCode(paddr) ==
          simeng::OS::masks::faults::pagetable::PENDING) {
        uop->setPendingTranslation(pendingState::WAITING);
        pendingInsnRequests_[downAlign(tgt.vaddr,
                                       simeng::OS::defaults::PAGE_SIZE)]
            .push_back(uop);
        return requestSuccess::TRANSLATION;
      }
    }
    uop->setPendingTranslation(pendingState::COMPLETE);
  }

  reqIds_++;

  // Initialise space in stores
  loadsStores_[STR].push_back({});

  // Create new inflight request
  std::shared_ptr<reqEntry> newReq =
      std::make_shared<reqEntry>(reqIds_, 0, uop);
  inFlightRequests_.push_back(newReq);

  // Generate requests
  assert(data.size() == targets.size() &&
         "[SimEng:MMU] Number of addresses does not match the number of data "
         "elements to write.");
  for (size_t i = 0; i < targets.size(); i++) {
    const auto& target = targets[i];
    // Format data
    const char* wdata = data[i].getAsVector<char>();
    std::vector<char> dt(wdata, wdata + target.size);
    // Create requests
    createWriteMemPackets(target, loadsStores_[STR].back(), dt, reqIds_, i);
  }
  // Mark MemPackets to be atomic if uop is an atomic operation
  if (uop->isStoreCond()) {
    for (size_t i = 0; i < loadsStores_[STR].back().size(); i++) {
      loadsStores_[STR].back()[i]->markAsAtomic();
    }
  }

  // Record total number of requests
  uint16_t totalReqs = static_cast<uint16_t>(loadsStores_[STR].back().size());
  inFlightRequests_.back()->totalPacketsRemaining_ = totalReqs;

  // Match or create MSHR for CLs accessed
  for (size_t i = 0; i < loadsStores_[STR].back().size(); i++) {
    uint64_t cl =
        downAlign(loadsStores_[STR].back()[i]->vaddr_, cacheLineWidth_);
    if (l1MSHRs_.find(cl) == l1MSHRs_.end()) {
      l1MSHRs_[cl] = {false, {}, 0};
    }

    if (l1MSHRs_.at(cl).associatedRequests_.size() == 0 &&
        l1MSHRs_.at(cl).lastInteraction_ + 1000 < ticks_) {
      l1MSHRs_.at(cl) = {false, {}, 0, ticks_};
    }

    // Update mshr counts if entry has missed
    if (l1MSHRs_.at(cl).hasMissed_) {
      totalActiveMSHRs_ += (l1MSHRs_.at(cl).associatedRequests_.size())
                               ? 1
                               : 1 + l1MSHRs_.at(cl).assocPRFs_;
    }
    l1MSHRs_.at(cl).associatedRequests_.push_back(newReq);
    l1MSHRs_.at(cl).lastInteraction_ = ticks_;
  }

  uop->setCycleMemSent(ticks_);
  uop->setCycleMemRecv(ticks_);
  return requestSuccess::SUCCESS;
}

requestSuccess MMU::requestWrite(
    const std::shared_ptr<MemoryAccessTarget> target, const RegisterValue& data,
    bool bypassRestrictions) {
  if (!bypassRestrictions) {
    // Check if space for request
    // If exclusive then no stores permitted if load still being processed
    if (exclusiveRequests_ && (loadsStores_[LD].size() != 0))
      return requestSuccess::LIMIT;
    // Check total limit isn't met if not exclusive
    if (!exclusiveRequests_ &&
        (loadsStores_[LD].size() + loadsStores_[STR].size() >= requestLimit_))
      return requestSuccess::LIMIT;
    // Check space left for a store
    if (loadsStores_[STR].size() >= storeRequestLimit_)
      return requestSuccess::LIMIT;

    if (totalActiveMSHRs_ >= miBufferSize_) {
      numCacheMSHRBlocks_++;
      return requestSuccess::CACHE_MSHR;
    }

    if (target->pendingTranslation_ != pendingState::COMPLETE) {
      uint64_t paddr = translate_(target->vaddr, tid_, false);
      if (simeng::OS::masks::faults::getFaultCode(paddr) ==
          simeng::OS::masks::faults::pagetable::PENDING) {
        target->pendingTranslation_ = pendingState::WAITING;
        pendingMemRequests_[downAlign(target->vaddr,
                                      simeng::OS::defaults::PAGE_SIZE)]
            .push_back(target);
        return requestSuccess::TRANSLATION;
      }
    }
    target->pendingTranslation_ = pendingState::COMPLETE;
  }

  reqIds_++;

  // Initialise space in stores
  loadsStores_[STR].push_back({});

  // Create new inflight request
  std::shared_ptr<reqEntry> newReq =
      std::make_shared<reqEntry>(reqIds_, 0, nullptr);
  inFlightRequests_.push_back(newReq);

  // Format data
  const char* wdata = data.getAsVector<char>();
  std::vector<char> dt(wdata, wdata + target->size);
  // Generate requests
  createWriteMemPackets(*(target.get()), loadsStores_[STR].back(), dt, reqIds_,
                        0);
  // Mark MemPackets to be untimed if bypassing restrictions
  if (bypassRestrictions) {
    for (size_t i = 0; i < loadsStores_[STR].back().size(); i++) {
      loadsStores_[STR].back()[i]->markAsUntimed();
    }
  }

  // Record total number of requests
  uint16_t totalReqs = static_cast<uint16_t>(loadsStores_[STR].back().size());
  inFlightRequests_.back()->totalPacketsRemaining_ = totalReqs;

  // Match or create MSHR for CLs accessed
  for (size_t i = 0; i < loadsStores_[STR].back().size(); i++) {
    uint64_t cl =
        downAlign(loadsStores_[STR].back()[i]->vaddr_, cacheLineWidth_);
    if (l1MSHRs_.find(cl) == l1MSHRs_.end()) {
      l1MSHRs_[cl] = {false, {}, 0};
    }

    if (l1MSHRs_.at(cl).associatedRequests_.size() == 0 &&
        l1MSHRs_.at(cl).lastInteraction_ + 1000 < ticks_) {
      l1MSHRs_.at(cl) = {false, {}, 0, ticks_};
    }

    // Update mshr counts if entry has missed
    if (l1MSHRs_.at(cl).hasMissed_) {
      totalActiveMSHRs_ += (l1MSHRs_.at(cl).associatedRequests_.size())
                               ? 1
                               : 1 + l1MSHRs_.at(cl).assocPRFs_;
    }
    l1MSHRs_.at(cl).associatedRequests_.push_back(newReq);
    l1MSHRs_.at(cl).lastInteraction_ = ticks_;
  }
  if (print_)
    std::cerr << "[SimEng]\t\tStore Data " << std::hex
              << (((1ull << 63) - 1) & target->id) << std::dec << "("
              << std::hex << reqIds_ << std::dec << ") with " << totalReqs
              << " reqs" << std::endl;

  return requestSuccess::SUCCESS;
}

requestSuccess MMU::requestWrite(const MemoryAccessTarget& target,
                                 const RegisterValue& data) {
  // Format data
  const char* wdata = data.getAsVector<char>();
  std::vector<char> dt(wdata, wdata + target.size);

  // Initialise space in stores
  reqIds_++;
  loadsStores_[STR].push_back({});

  // Create new inflight request
  std::shared_ptr<reqEntry> newReq =
      std::make_shared<reqEntry>(reqIds_, 0, nullptr);
  inFlightRequests_.push_back(newReq);

  // Create requests
  createWriteMemPackets(target, loadsStores_[STR].back(), dt, reqIds_, 0);

  // Record total number of requests
  uint16_t totalReqs = static_cast<uint16_t>(loadsStores_[STR].back().size());
  inFlightRequests_.back()->totalPacketsRemaining_ = totalReqs;

  for (uint16_t i = 0; i < totalReqs; i++)
    loadsStores_[STR].back()[i]->markAsUntimed();

  // Match or create MSHR for CLs accessed
  for (size_t i = 0; i < loadsStores_[STR].back().size(); i++) {
    uint64_t cl =
        downAlign(loadsStores_[STR].back()[i]->vaddr_, cacheLineWidth_);
    if (l1MSHRs_.find(cl) == l1MSHRs_.end()) {
      l1MSHRs_[cl] = {false, {}, 0};
    }

    if (l1MSHRs_.at(cl).associatedRequests_.size() == 0 &&
        l1MSHRs_.at(cl).lastInteraction_ + 1000 < ticks_) {
      l1MSHRs_.at(cl) = {false, {}, 0, ticks_};
    }

    // Update mshr counts if entry has missed
    if (l1MSHRs_.at(cl).hasMissed_) {
      totalActiveMSHRs_ += (l1MSHRs_.at(cl).associatedRequests_.size())
                               ? 1
                               : 1 + l1MSHRs_.at(cl).assocPRFs_;
    }
    l1MSHRs_.at(cl).associatedRequests_.push_back(newReq);
    l1MSHRs_.at(cl).lastInteraction_ = ticks_;
  }
  return requestSuccess::SUCCESS;
}

void MMU::requestInstrRead(const MemoryAccessTarget& target) {
  assert(isAligned(target) &&
         "[SimEng:MMU] Unaligned instruction read requests are not "
         "permitted.");
  // Create and fire off request
  std::unique_ptr<memory::MemPacket> insRequest = MemPacket::createReadRequest(
      target.vaddr, target.size, target.id, 0, tid_);
  insRequest->packetId_ = packetIds_++;
  insRequest->markAsUntimed();
  insRequest->markAsInstrRead();
  issueRequest(std::move(insRequest));
}

requestSuccess MMU::requestTranslation(
    const std::shared_ptr<Instruction>& uop) {

  if (totalActiveMSHRs_ >= miBufferSize_) {
    numCacheMSHRBlocks_++;
    return requestSuccess::CACHE_MSHR;
  }

  const auto& targets = uop->getGeneratedAddresses();
  if (uop->getPendingTranslation() != pendingState::COMPLETE) {
    for (const auto& tgt : targets) {
      uint64_t paddr = translate_(tgt.vaddr, tid_, false);
      if (simeng::OS::masks::faults::getFaultCode(paddr) ==
          simeng::OS::masks::faults::pagetable::PENDING) {
        uop->setPendingTranslation(pendingState::WAITING);
        pendingInsnRequests_[downAlign(tgt.vaddr,
                                       simeng::OS::defaults::PAGE_SIZE)]
            .push_back(uop);
        return requestSuccess::TRANSLATION;
      }
    }
    uop->setPendingTranslation(pendingState::COMPLETE);
  }

  return requestSuccess::SUCCESS;
}

const span<MemoryReadResult> MMU::getCompletedInstrReads() const {
  return {const_cast<MemoryReadResult*>(completedInstrReads_.data()),
          completedInstrReads_.size()};
}

void MMU::supplyDelayedTranslation(uint64_t vaddr, uint64_t paddr) {
  uint64_t alignedVaddr = downAlign(vaddr, simeng::OS::defaults::PAGE_SIZE);
  auto it = pendingRequests_.find(alignedVaddr);
  if (it != pendingRequests_.end()) {
    // Check for translation failure
    uint64_t faultCode = simeng::OS::masks::faults::getFaultCode(paddr);
    if (faultCode == simeng::OS::masks::faults::pagetable::DATA_ABORT) {
      for (size_t i = 0; i < it->second.size(); i++) {
        it->second[i]->markAsFaulty();
        port_->recieve(std::move(it->second[i]));
      }
    } else {
      // Release MemPacket back to loadsStores_
      for (size_t i = 0; i < it->second.size(); i++) {
        uint8_t idx = it->second[i]->isRead() ? LD : STR;
        loadsStores_[idx].push_back({});
        loadsStores_[idx].back().push_back(std::move(it->second[i]));
      }
    }
    pendingRequests_.erase(it);
  }

  auto itI = pendingInsnRequests_.find(alignedVaddr);
  if (itI != pendingInsnRequests_.end()) {
    for (size_t i = 0; i < itI->second.size(); i++) {
      itI->second[i]->setPendingTranslation(pendingState::COMPLETE);
    }
    pendingInsnRequests_.erase(itI);
  }

  auto itM = pendingMemRequests_.find(alignedVaddr);
  if (itM != pendingMemRequests_.end()) {
    for (size_t i = 0; i < itM->second.size(); i++) {
      itM->second[i]->pendingTranslation_ = pendingState::COMPLETE;
    }
    pendingMemRequests_.erase(itM);
  }
}

void MMU::clearCompletedIntrReads() { completedInstrReads_.clear(); }

bool MMU::hasPendingRequests() const {
  return (pendingInsnRequests_.size() + pendingMemRequests_.size() +
          pendingRequests_.size() + inFlightRequests_.size()) > 0;
}

void MMU::setTid(uint64_t tid) { tid_ = tid; }
uint64_t MMU::getTid() { return tid_; }

std::shared_ptr<Port<std::unique_ptr<MemPacket>>> MMU::initPort() {
  port_ = std::make_shared<Port<std::unique_ptr<MemPacket>>>();
  auto fn = [this](std::unique_ptr<MemPacket> packet) -> void {
    uint64_t pktCL = downAlign(packet->vaddr_, cacheLineWidth_);
    if (print_)
      std::cerr << "[SimEng]\t\t\t" << std::hex
                << (((1ull << 63) - 1) & packet->insnSeqId_) << std::dec
                << " returned on CL " << (packet->isRead() ? "read" : "write")
                << (packet->isStoreAddr() ? " (storeAddr)" : "")
                << (packet->isStoreData() ? " (storeData)" : "")
                << (packet->isInstrRead() ? " (insnRead)" : "")
                << (packet->isPrefetch() ? " (prefetch)" : "") << " access "
                << std::hex << pktCL << std::dec << "(" << std::hex
                << packet->vaddr_ << std::dec << ":" << packet->size_ << ")"
                << std::endl;

    if (packet->isInstrRead()) {
      if (packet->isFaulty() || packet->ignore()) {
        // If faulty or ignored, return no data. This signals a data abort.
        completedInstrReads_.push_back({{packet->vaddr_, packet->size_},
                                        RegisterValue(),
                                        packet->insnSeqId_});
        return;
      }
      completedInstrReads_.push_back(
          {{packet->vaddr_, packet->size_},
           RegisterValue(packet->payload().data(), packet->size_),
           packet->insnSeqId_});
      return;
    }

    // Get inflight entry
    uint64_t seqId = packet->insnSeqId_;
    auto reqItr = inFlightRequests_.begin();
    while (reqItr != inFlightRequests_.end()) {
      if ((*reqItr)->reqId_ == seqId) break;
      reqItr++;
    }
    if (reqItr == inFlightRequests_.end()) return;

    // Remove from MSHR if present
    if (l1MSHRs_.find(pktCL) != l1MSHRs_.end()) {
      l1MSHRs_.at(pktCL).lastInteraction_ = ticks_;

      auto mshrItr = l1MSHRs_.at(pktCL).associatedRequests_.begin();
      while (mshrItr != l1MSHRs_.at(pktCL).associatedRequests_.end()) {
        if ((*mshrItr)->reqId_ == (*reqItr)->reqId_) {
          mshrItr = l1MSHRs_.at(pktCL).associatedRequests_.erase(mshrItr);
          if (l1MSHRs_.at(pktCL).hasMissed_) {
            totalActiveMSHRs_--;
            if (print_)
              std::cerr << "[SimEng]\t\t\t\t" << std::hex << pktCL << std::dec
                        << " MSHR deducted from "
                        << l1MSHRs_.at(pktCL).associatedRequests_.size()
                        << " request remain" << std::endl;
          }
          break;
        }
        mshrItr++;
      }

      if (l1MSHRs_.at(pktCL).associatedRequests_.size() == 0) {
        if (l1MSHRs_.at(pktCL).hasMissed_) {
          totalActiveMSHRs_ -= l1MSHRs_.at(pktCL).assocPRFs_;
        }
        l1MSHRs_.erase(pktCL);
      }
    }

    // Early return on software prefetch packet
    if (packet->isPrefetch()) {
      inFlightRequests_.erase(reqItr);
      return;
    }

    if (packet->isRead()) {
      if (packet->isStoreData()) {
        (*reqItr)->totalPacketsRemaining_--;
        if ((*reqItr)->totalPacketsRemaining_ == 0) {
          inFlightRequests_.erase(reqItr);
        } else {
          if (print_) {
            std::cerr << "[SimEng]\t\t\t" << (*reqItr)->totalPacketsRemaining_
                      << " resubmitted store data packets left" << std::endl;
          }
        }
      } else if (packet->isStoreAddr()) {
        (*reqItr)->totalPacketsRemaining_--;
        if ((*reqItr)->totalPacketsRemaining_ == 0) {
          (*reqItr)->insn_->setCycleMemRecv(ticks_);
          inFlightRequests_.erase(reqItr);
        } else {
          if (print_) {
            std::cerr << "[SimEng]\t\t\t" << (*reqItr)->totalPacketsRemaining_
                      << " store addr packets left" << std::endl;
          }
        }
      } else {
        readResponses_.at((*reqItr)->reqId_)
            .at(packet->packetOrderId_)
            .at(packet->packetSplitId_) = std::move(packet);
        (*reqItr)->totalPacketsRemaining_--;
        if ((*reqItr)->totalPacketsRemaining_ == 0) {
          // All packets have come back, supply load instruction all data
          supplyLoadInsnData(seqId);
        } else {
          if (print_)
            std::cerr << "[SimEng]\t\t\t" << (*reqItr)->totalPacketsRemaining_
                      << " load packets left" << std::endl;
        }
      }
    } else if (packet->isWrite()) {
      (*reqItr)->totalPacketsRemaining_--;
      // If any one packet belonging to the uop fails, currently mark is
      // as failed
      if (packet->hasFailed()) (*reqItr)->failed_ = true;

      if ((*reqItr)->totalPacketsRemaining_ == 0) {
        if ((*reqItr)->insn_ != nullptr) {
          if ((*reqItr)->insn_->isStoreCond()) {
            (*reqItr)->insn_->updateCondStoreResult(!(*reqItr)->failed_);
          }
        }
        inFlightRequests_.erase(reqItr);
      } else {
        if (print_) {
          std::cerr << "[SimEng]\t\t\t" << (*reqItr)->totalPacketsRemaining_
                    << " store data packets left" << std::endl;
        }
      }
    }
  };
  port_->registerReceiver(fn);
  return port_;
}

void MMU::issueRequest(std::unique_ptr<MemPacket> request,
                       uint64_t delayedTranslation) {
  numReqsInCycle_++;
  if (print_)
    std::cerr << "[SimEng]\t\t\tAttempting issue of "
              << (request->isRead() ? "read " : "write ")
              << (request->isStoreAddr() ? "(storeAddr) " : "")
              << (request->isStoreData() ? "(storeData) " : "")
              << (request->isInstrRead() ? "(insnRead) " : "") << std::hex
              << (((1ull << 63) - 1) & request->insnSeqId_) << std::dec << ":"
              << std::hex << request->vaddr_ << std::dec << std::endl;

  // Translate the address (the page table is consulted directly)
  uint64_t paddr = (delayedTranslation != std::numeric_limits<uint64_t>::max())
                       ? delayedTranslation
                       : translate_(request->vaddr_, tid_, false);
  uint64_t faultCode = simeng::OS::masks::faults::getFaultCode(paddr);

  if (faultCode == simeng::OS::masks::faults::pagetable::DATA_ABORT) {
    if (print_) {
      std::cerr << "[SimEng]\t\t\tDATA_ABORT" << std::endl;
    }
    request->markAsFaulty();
    port_->recieve(std::move(request));
    return;
  }

  if (faultCode == simeng::OS::masks::faults::pagetable::PENDING) {
    if (print_) std::cerr << "[SimEng]\t\t\tPENDING" << std::endl;
    // Record the wanted translation if it is currently bein resolved
    // asynchronously
    uint64_t alignedVaddr =
        downAlign(request->vaddr_, simeng::OS::defaults::PAGE_SIZE);
    pendingRequests_[alignedVaddr].push_back(std::move(request));
    return;
  }

  if (faultCode == simeng::OS::masks::faults::pagetable::IGNORED) {
    if (print_) std::cerr << "[SimEng]\t\t\tIGNORED" << std::endl;
    request->markAsIgnored();
  } else {
    request->paddr_ = paddr;
  }

  if (print_) std::cerr << "[SimEng]\t\t\tSENT" << std::endl;
  if (request->isInstrRead())
    numInsnReads_++;
  else if (request->isRead()) {
    numDataReads_++;
  } else if (request->isWrite()) {
    numDataWrites_++;
  }

  port_->send(std::move(request));
}

bool MMU::isAligned(const MemoryAccessTarget& target) const {
  assert(target.size != 0 &&
         "[SimEng:MMU] Cannot have a memory target size of 0.");
  uint64_t startAddr = target.vaddr;
  // Must -1 from end address as vaddr + size will give the address at end
  // of region, but this address is not written to. i.e. vaddr = 0, size =
  // 4 :  | | | | | | | |
  //                      Addr:  0 1 2 3 4 5 6 7
  //                             ^-------^
  //                              Payload
  // End address is 4, but we do not write to address 4 hence this is
  // allowed to be a cache line boundary.
  uint64_t endAddr = target.vaddr + target.size - 1;
  // If start and end address down align to same value (w.r.t cache line
  // width), then memory target is aligned.
  return (downAlign(startAddr, cacheLineWidth_) ==
          downAlign(endAddr, cacheLineWidth_));
}

void MMU::createReadMemPackets(
    const MemoryAccessTarget& target,
    std::vector<std::unique_ptr<MemPacket>>& outputVec, const uint64_t rId,
    const uint16_t pktOrderId, bool noResponse) {
  if (isAligned(target)) {
    std::unique_ptr<memory::MemPacket> req = MemPacket::createReadRequest(
        target.vaddr, target.size, rId, pktOrderId, tid_);
    req->packetId_ = packetIds_++;
    outputVec.push_back(std::move(req));
    if (!noResponse) {
      // Resize response data structure to equal the number of packets
      // created
      if (readResponses_.find(rId) == readResponses_.end())
        readResponses_[rId] =
            std::map<uint16_t, std::vector<std::unique_ptr<MemPacket>>>();

      if (readResponses_.at(rId).find(pktOrderId) ==
          readResponses_.at(rId).end())
        readResponses_.at(rId)[pktOrderId] =
            std::vector<std::unique_ptr<MemPacket>>();

      readResponses_.at(rId).at(pktOrderId).resize(1);
    }
  } else {
    uint64_t nextAddr = target.vaddr;
    uint64_t remSize = static_cast<uint64_t>(target.size);
    uint16_t nextSplitId = 0;
    while (remSize != 0) {
      // Get size of next target region
      uint16_t regSize = std::min(
          (downAlign(nextAddr, cacheLineWidth_) + cacheLineWidth_) - nextAddr,
          remSize);
      // Create MemPacket
      auto req = MemPacket::createReadRequest(nextAddr, regSize, rId,
                                              pktOrderId, tid_);
      req->packetId_ = packetIds_++;
      req->packetSplitId_ = nextSplitId;
      outputVec.push_back(std::move(req));
      // Update vars
      nextAddr += regSize;
      remSize -= regSize;
      nextSplitId++;
    }
    if (!noResponse) {
      // Resize response data structure to equal the number of packets
      // created
      if (readResponses_.find(rId) == readResponses_.end())
        readResponses_[rId] =
            std::map<uint16_t, std::vector<std::unique_ptr<MemPacket>>>();

      if (readResponses_.at(rId).find(pktOrderId) ==
          readResponses_.at(rId).end())
        readResponses_.at(rId)[pktOrderId] =
            std::vector<std::unique_ptr<MemPacket>>();

      readResponses_.at(rId).at(pktOrderId).resize(nextSplitId);
    }
  }
}

void MMU::createWriteMemPackets(
    const MemoryAccessTarget& target,
    std::vector<std::unique_ptr<MemPacket>>& outputVec,
    const std::vector<char>& data, const uint64_t rId,
    const uint16_t pktOrderId) {
  if (isAligned(target)) {
    std::unique_ptr<MemPacket> req = MemPacket::createWriteRequest(
        target.vaddr, target.size, rId, pktOrderId, tid_, data);
    req->packetId_ = packetIds_++;
    outputVec.push_back(std::move(req));
  } else {
    uint64_t nextAddr = target.vaddr;
    uint64_t remSize = static_cast<uint64_t>(target.size);
    uint16_t nextSplitId = 0;
    std::vector<char> remData = data;
    while (remSize != 0) {
      // Get size of next target region
      uint16_t regSize = std::min(
          (downAlign(nextAddr, cacheLineWidth_) + cacheLineWidth_) - nextAddr,
          remSize);
      // Get data for this region
      auto regData =
          std::vector<char>(remData.begin(), remData.begin() + regSize);
      // Create MemPacket
      auto req = MemPacket::createWriteRequest(nextAddr, regSize, rId,
                                               pktOrderId, tid_, regData);
      req->packetId_ = packetIds_++;
      req->packetSplitId_ = nextSplitId;
      outputVec.push_back(std::move(req));
      // Update vars
      nextAddr += regSize;
      remSize -= regSize;
      nextSplitId++;
      remData = std::vector<char>(remData.begin() + regSize, remData.end());
    }
  }
}

void MMU::supplyLoadInsnData(const uint64_t rId) {
  // Get reference to instruction for easier access
  auto reqItr = inFlightRequests_.begin();
  while (reqItr != inFlightRequests_.end()) {
    if ((*reqItr)->reqId_ == rId) break;
    reqItr++;
  }

  auto& insn = (*reqItr)->insn_;
  insn->setCycleMemRecv(ticks_);

  // Get map of all packets, grouped by packetOrderId
  auto& packets = readResponses_.at(rId);

  for (size_t i = 0; i < packets.size(); i++) {
    // Get vector containing all packets associated to a single target
    auto& pktVec = packets[i];
    assert(pktVec.size() > 0 &&
           "[SimEng:MMU] Empty read response packet vector.");

    uint64_t addr = pktVec[0]->vaddr_;
    // Do early check on first packet for data abort
    if (pktVec[0]->isFaulty()) {
      // If faulty, return no data. This signals a data abort.
      insn->supplyData(addr, RegisterValue());
      continue;
    }
    // Initialise values with first package
    std::vector<char> mergedData = pktVec[0]->payload();
    uint16_t mergedSize = pktVec[0]->size_;
    bool isFaulty = false;
    // Loop over any remaining packets due to a split
    for (size_t j = 1; j < pktVec.size(); j++) {
      if (pktVec[j]->isFaulty()) {
        // If faulty, return no data. This signals a data abort.
        insn->supplyData(addr, RegisterValue());
        isFaulty = true;
        break;
      }
      // Increase merged size
      mergedSize += pktVec[j]->size_;
      // Concatonate the payload data
      auto& tempData = pktVec[j]->payload();
      mergedData.insert(mergedData.end(), tempData.begin(), tempData.end());
    }
    // Supply data to instruction
    if (!isFaulty) {
      insn->supplyData(addr, {mergedData.data(), mergedSize});
    }
  }
  assert(insn->hasAllData() &&
         "[SimEng:MMU] Load instruction was supplied memory data but is "
         "still "
         "waiting on further data to be supplied.");
  // Instruction now has all data, remove entry
  inFlightRequests_.erase(reqItr);
}

void MMU::markMiss(uint64_t vAddr, uint8_t type) {
  numCacheMisses_++;
  // Record which address missed so the totalActiveMSHRs_ can be appropriately
  // decremented later
  uint64_t cl = downAlign(vAddr, cacheLineWidth_);
  if (l1MSHRs_.find(cl) != l1MSHRs_.end()) {
    l1MSHRs_.at(cl).lastInteraction_ = ticks_;
    if (l1MSHRs_.at(cl).hasMissed_ == false) {
      l1MSHRs_.at(cl).hasMissed_ = true;
      if (type != 3 ||
          (type == 3 && l1MSHRs_.at(cl).associatedRequests_.size())) {
        totalActiveMSHRs_ += l1MSHRs_.at(cl).associatedRequests_.size() +
                             l1MSHRs_.at(cl).assocPRFs_;
      }

      if (print_) {
        std::cerr << "[SimEng]\t\t\t\t";
        if (type == 0)
          std::cerr << "Read ";
        else if (type == 1)
          std::cerr << "Write ";
        else if (type == 3)
          std::cerr << "Prf ";
        std::cerr << std::hex << cl << std::dec
                  << " MSHR marked as missed, adding "
                  << l1MSHRs_.at(cl).associatedRequests_.size() +
                         l1MSHRs_.at(cl).assocPRFs_
                  << " requests to the totalActiveMSHRs_ count" << std::endl;
        for (const auto& req : l1MSHRs_.at(cl).associatedRequests_) {
          std::cerr << "[SimEng]\t\t\t\t\t" << std::hex << req->reqId_
                    << std::dec << std::endl;
        }
      }
    }
  }
}

void MMU::notifyPrefetch(uint64_t paddr, uint64_t vaddr, uint64_t size) {
  prfsInCycle++;
  prfBandwith += size;

  if (l1MSHRs_.find(vaddr) == l1MSHRs_.end()) {
    l1MSHRs_[vaddr] = {false, {}, 1, ticks_};
  } else if (l1MSHRs_.at(vaddr).associatedRequests_.size() == 0 &&
             l1MSHRs_.at(vaddr).lastInteraction_ + 1000 < ticks_) {
    l1MSHRs_.at(vaddr) = {false, {}, 1, ticks_};
  } else {
    l1MSHRs_.at(vaddr).assocPRFs_++;
  }

  // Update mshr counts if entry has missed
  if (l1MSHRs_.at(vaddr).hasMissed_ &&
      l1MSHRs_.at(vaddr).associatedRequests_.size()) {
    totalActiveMSHRs_++;
  }
}
}  // namespace memory
}  // namespace simeng
