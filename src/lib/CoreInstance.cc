#include "simeng/CoreInstance.hh"

namespace simeng {

CoreInstance::CoreInstance(
    std::shared_ptr<memory::MMU> mmu, arch::sendSyscallToHandler handleSyscall,
    std::function<void(OS::cpuContext, uint16_t, CoreStatus, uint64_t)> updateCoreDescInOS)
    : config_(config::SimInfo::getConfig()),
      mmu_(mmu),
      handleSyscall_(handleSyscall),
      updateCoreDescInOS_(updateCoreDescInOS),
      kernel_(kernel::Linux(
          config_["CPU-Info"]["Special-File-Dir-Path"].as<std::string>())) {
  createCore();
}

void CoreInstance::createCore() {
  // Create the architecture and operand bypass map, with knowledge of the OS 
  // std::string bypassMapType = config_[][].as<stdLLstring>();
  if (config::SimInfo::getISA() == config::ISA::RV64) {
    arch_ = std::make_unique<arch::riscv::Architecture>();
    
  } else if (config::SimInfo::getISA() == config::ISA::AArch64) {
    arch_ = std::make_unique<arch::aarch64::Architecture>();
  }

  std::string predictorType =
      config_["Branch-Predictor"]["Type"].as<std::string>();
  if (predictorType == "Generic") {
    predictor_ = std::make_unique<GenericPredictor>();
  } else if (predictorType == "Perceptron") {
    predictor_ = std::make_unique<PerceptronPredictor>();
  } else if (predictorType == "TAGE") {
    predictor_ = std::make_unique<TAGEPredictor>();
  }

  // Extract the port arrangement from the config file
  auto config_ports = config_["Ports"];
  std::vector<std::vector<uint16_t>> portArrangement(
      config_ports.num_children());
  for (size_t i = 0; i < config_ports.num_children(); i++) {
    auto config_groups = config_ports[i]["Instruction-Group-Support-Nums"];
    // Read groups in associated port
    for (size_t j = 0; j < config_groups.num_children(); j++) {
      uint16_t grp = config_groups[j].as<uint16_t>();
      portArrangement[i].push_back(grp);
    }
  }

  // Initialise the desired port allocator
  std::string portAllocatorType =
      config_["Port-Allocator"]["Type"].as<std::string>();
  if (portAllocatorType == "Balanced") {
    portAllocator_ =
        std::make_unique<pipeline::BalancedPortAllocator>(portArrangement);
  } else if (portAllocatorType == "A64FX") {
    portAllocator_ =
        std::make_unique<pipeline::A64FXPortAllocator>(portArrangement);
  } else if (portAllocatorType == "M1") {
    // Extract the reservation station arrangement from the config file
    auto config_rs = config_["Reservation-Stations"];
    std::vector<std::pair<uint16_t, uint64_t>> rsArrangement;
    for (size_t i = 0; i < config_rs.num_children(); i++) {
      auto config_rs_ports = config_rs[i]["Port-Nums"];
      for (size_t j = 0; j < config_rs_ports.num_children(); j++) {
        uint16_t port = config_rs_ports[j].as<uint16_t>();
        if (static_cast<uint16_t>(rsArrangement.size()) < port + 1) {
          rsArrangement.resize(port + 1);
        }
        rsArrangement[port] = {i, config_rs[i]["Size"].as<uint64_t>()};
      }
    }
    portAllocator_ = std::make_unique<pipeline::M1PortAllocator>(
        portArrangement, rsArrangement);
  } else {
    std::cout << "[SimEng:CoreInstnce] Invalid Port Allocator type selected."
              << std::endl;
    exit(EXIT_FAILURE);
  }

  // Construct the core object based on the defined simulation mode
  uint64_t entryPoint = process_->getEntryPoint();
  if (config::SimInfo::getSimMode() == config::SimulationMode::Emulation) {
    core_ = std::make_shared<models::emulation::Core>(
        *instructionMemory_, *dataMemory_, entryPoint, processMemorySize_,
        *arch_);
  } else if (config::SimInfo::getSimMode() ==
             config::SimulationMode::InOrderPipelined) {
    core_ = std::make_shared<models::inorder::Core>(
        *instructionMemory_, *dataMemory_, processMemorySize_, entryPoint,
        *arch_, *predictor_);
  } else if (config::SimInfo::getSimMode() ==
             config::SimulationMode::Outoforder) {
    core_ = std::make_shared<models::outoforder::Core>(
        *instructionMemory_, *dataMemory_, processMemorySize_, entryPoint,
        *arch_, *predictor_, *portAllocator_, config_);
  }

  createSpecialFileDirectory();

  return;
}

void CoreInstance::createSpecialFileDirectory() {
  // Create the Special Files directory if indicated to do so in Config
  if (config::SimInfo::getGenSpecFiles()) {
    SpecialFileDirGen SFdir = SpecialFileDirGen();
    // Remove any current special files dir
    SFdir.RemoveExistingSFDir();
    // Create new special files dir
    SFdir.GenerateSFDir();
  }

  return;
}

std::shared_ptr<Core> CoreInstance::getCore() const {
  if (core_ == nullptr) {
    std::cerr
        << "[SimEng:CoreInstance] Core object not constructed. If either data "
           "or instruction memory "
           "interfaces are marked as an `External` type, they must be set "
           "manually and then core's creation must be called manually."
        << std::endl;
    exit(1);
  }
  return core_;
}

std::shared_ptr<memory::MemoryInterface> CoreInstance::getDataMemory() const {
  if (setDataMemory_ && (dataMemory_ == nullptr)) {
    std::cerr << "[SimEng:CoreInstance] `External` data memory object not set."
              << std::endl;
    exit(1);
  }
  return dataMemory_;
}

std::shared_ptr<memory::MemoryInterface> CoreInstance::getInstructionMemory()
    const {
  if (setInstructionMemory_ && (instructionMemory_ == nullptr)) {
    std::cerr
        << "`[SimEng:CoreInstance] External` instruction memory object not set."
        << std::endl;
    exit(1);
  }
  return instructionMemory_;
}

std::shared_ptr<char> CoreInstance::getProcessImage() const {
  return processMemory_;
}

uint64_t CoreInstance::getProcessImageSize() const {
  return processMemorySize_;
}

uint64_t CoreInstance::getHeapStart() const { return process_->getHeapStart(); }

}  // namespace simeng
