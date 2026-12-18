#include "RegressionTest.hh"

#include <iostream>
#include <string>

#include "simeng/Core.hh"
#include "simeng/OS/Process.hh"
#include "simeng/OS/SimOS.hh"
#include "simeng/Port.hh"
#include "simeng/branchpredictors/GenericPredictor.hh"
#include "simeng/branchpredictors/PerceptronPredictor.hh"
#include "simeng/config/SimInfo.hh"
#include "simeng/config/yaml/ryml.hh"
#include "simeng/memory/FixedLatencyMemory.hh"
#include "simeng/memory/MemPacket.hh"
#include "simeng/memory/SimpleMem.hh"
#include "simeng/models/emulation/Core.hh"
// #include "simeng/models/inorder/Core.hh"
#include "simeng/models/outoforder/Core.hh"

RegressionTest::~RegressionTest() { delete[] code_; }

void RegressionTest::SetUp() {
  // Only run emulation tests
  if (std::get<0>(GetParam()) != CoreType::EMULATION) {
    GTEST_SKIP();
  }
}

void RegressionTest::TearDown() {
  if (stdoutCaptured_) {
    std::cout << testing::internal::GetCapturedStdout();
  }
}

void RegressionTest::run(const char* source, const char* triple,
                         const char* extensions) {
  programFinished_ = false;
                           
  // Capture stdout before running the test
  testing::internal::CaptureStdout();
  stdoutCaptured_ = true;

  // Asemble the source code into a flat binary
  assemble(source, triple, extensions);
  if (HasFatalFailure()) return;
  
  // Generate the predefined model config
  generateConfig();

  // Since SimInfo is static, rebuild from new config
  simeng::config::SimInfo::reBuild();

  // Get memory configuration
  ryml::ConstNodeRef dram = 
      simeng::config::SimInfo::getConfig()["Memory-Hierarchy"]["DRAM"];

  const size_t memorySize = 
      simeng::config::SimInfo::getValue<size_t>(dram["Size"]);

  // Initialise simulated memory
  const std::string memoryModel = 
      simeng::config::SimInfo::getValue<std::string>(dram["Interface-Type"]);

  if (memoryModel == "Fixed") {
      memory_ = std::make_shared<simeng::memory::FixedLatencyMemory>(
          memorySize,
          simeng::config::SimInfo::getValue<uint16_t>(dram["Access-Latency"])
      );
  } else {
      memory_ = std::make_shared<simeng::memory::SimpleMem>(
          memorySize
      );
  }

  // Get simulation objects needed to forward simulation
  auto sendSyscallResultToCore =
      [this](const simeng::OS::SyscallResult result) {
          core_->receiveSyscallResult(result);
          return;
      };

  // Initialise a SimOS object & create initial process from test assembly code
  OS_ = std::make_shared<simeng::OS::SimOS>(
      memory_,
      simeng::span<char>(reinterpret_cast<char*>(code_), codeSize_),
      sendSyscallResultToCore,
      []() {}
  );

  // Initial process is always 1
  uint64_t procTID = 1;
  process_ = OS_->getProcess(procTID);
  ASSERT_TRUE(process_->isValid());
  processMemorySize_ = process_->context_.progByteLen;

  // Create the architecture
  architecture_ = createArchitecture();

  // Create MMU
  std::shared_ptr<simeng::memory::MMU> mmu =
      std::make_shared<simeng::memory::MMU>(OS_->getVAddrTranslator(), []() {});
  mmu->setTid(procTID);

  // Set up MMU->Memory connection
  memPort_ = std::make_unique<simeng::PortMediator<std::unique_ptr<simeng::memory::MemPacket>>>();
  auto port1 = mmu->initPort();
  auto port2 = memory_->initMemPort();
  memPort_->connect(port1, port2);
  
  std::function<void(simeng::OS::cpuContext, uint16_t, simeng::CoreStatus, uint64_t)>
      haltCoreDescInOS = [this](
          simeng::OS::cpuContext ctx, 
          uint16_t coreId, 
          simeng::CoreStatus status, 
          uint64_t ticks) {
              OS_->updateCoreDesc(ctx, coreId, status, ticks);
              return;
      };

  ASSERT_LT(process_->getHeapStart() + initialHeapData_.size(), 
      process_->getStackPointer());

  uint64_t addr = process_->translate(process_->getHeapStart());
  memory_->sendUntimedData(initialHeapData_, addr, initialHeapData_.size());

  // Create the core model
  switch(std::get<0>(GetParam())) {
    case EMULATION:
      core_ = std::make_shared<simeng::models::emulation::Core>(
        *architecture_, mmu, OS_->getSyscallReceiver(), haltCoreDescInOS
      );
      break;
    case INORDER:
      ASSERT_TRUE(false) << "INORDER core model not yet implemented";
      break;
    case OUTOFORDER:
      predictor_ = std::make_unique<simeng::GenericPredictor>();
      portAllocator_ = createPortAllocator();
      core_ = std::make_shared<simeng::models::outoforder::Core>(
        *architecture_, *predictor_, mmu, 
        *createPortAllocator(), OS_->getSyscallReceiver(), haltCoreDescInOS
      );
      break;  
  }

  core_->setCoreId(1);

  proxy_ = std::make_shared<simeng::OS::CoreProxy>();

  proxy_->getCoreInfo = [this](uint16_t coreId, bool forClone) {
    uint64_t ticks = core_->getCurrentProcTicks();
    simeng::OS::cpuContext ctx = core_->getCurrentContext();
    simeng::CoreStatus status = core_->getStatus();
    simeng::OS::CoreInfo info = {coreId, status, ctx, ticks};
    OS_->receiveCoreInfo(info, forClone);
    return;
  };

  proxy_->interrupt = [this](uint16_t coreId) {
    OS_->receiveInterruptResponse(core_->interrupt(), coreId);
    return;
  };

  proxy_->schedule = [this](uint16_t coreId, simeng::OS::cpuContext ctx) {
    core_->schedule(ctx);
    return;
  };

  OS_->registerCore(core_->getCoreId(), core_->getStatus(), core_->getCurrentContext(), true);
  OS_->registerCoreProxy(*proxy_);

  // Run the OS and core model until the program is complete
  while (!(OS_->hasHalted()) || mmu->hasPendingRequests()) {
    ASSERT_LT(numTicks_, maxTicks_) << "Maximum tick count exceeded.";
    OS_->tick();
    core_->tick();
    mmu->tick();
    memory_->tick();
    numTicks_ += 1;
  }

  stdout_ = testing::internal::GetCapturedStdout();
  stdoutCaptured_ = false;
  std::cout << stdout_;

  programFinished_ = true;
}

void RegressionTest::checkGroup(const char* source, const char* triple,
                                const char* extensions,
                                const std::vector<uint16_t>& expectedGroups) {
  assemble(source, triple, extensions);
  if (HasFatalFailure()) return;
  
  generateConfig();
  simeng::config::SimInfo::reBuild();

  architecture_ = createArchitecture();
  if (HasFatalFailure()) return;

  std::vector<std::shared_ptr<simeng::Instruction>> macroOp;
  architecture_->predecode(code_, 4, 0, macroOp);

  // Check that there is one expectation group per micro-op
  EXPECT_EQ(macroOp.size(), expectedGroups.size());

  // Check the assigned and expected group for each micro-op match
  for (size_t i = 0; i < macroOp.size(); i++) {
    auto group = macroOp[i]->getGroup();
    EXPECT_EQ(group, expectedGroups[i]);
  }
}

void RegressionTest::assemble(const char* source, const char* triple,
                              const char* extensions) {
  // Get LLVM target
  std::string errStr;
  const llvm::Target* target =
      llvm::TargetRegistry::lookupTarget(triple, errStr);
  ASSERT_NE(target, nullptr) << errStr;

  // Create source buffer from assembly
  llvm::SourceMgr srcMgr;
  llvm::ErrorOr<std::unique_ptr<llvm::MemoryBuffer>> srcBuffer =
      llvm::MemoryBuffer::getMemBuffer(source);
  ASSERT_TRUE(srcBuffer) << "Failed to create LLVM source buffer";
  srcMgr.AddNewSourceBuffer(std::move(*srcBuffer), llvm::SMLoc());

  // Create MC register info
  std::unique_ptr<llvm::MCRegisterInfo> regInfo(
      target->createMCRegInfo(triple));
  ASSERT_NE(regInfo, nullptr) << "Failed to create LLVM register info";

  // Create MC asm info
  llvm::MCTargetOptions options;
#if SIMENG_LLVM_VERSION < 10
  std::unique_ptr<llvm::MCAsmInfo> asmInfo(
      target->createMCAsmInfo(*regInfo, triple));
#else
  std::unique_ptr<llvm::MCAsmInfo> asmInfo(
      target->createMCAsmInfo(*regInfo, triple, options));
#endif
  ASSERT_NE(asmInfo, nullptr) << "Failed to create LLVM asm info";

  // Create MC context and object file info
  llvm::MCObjectFileInfo objectFileInfo;
#if SIMENG_LLVM_VERSION < 13
  llvm::MCContext context(asmInfo.get(), regInfo.get(), &objectFileInfo,
                          &srcMgr);
  objectFileInfo.InitMCObjectFileInfo(llvm::Triple(triple), false, context,
                                      false);
#endif

  // Create MC subtarget info
  std::unique_ptr<llvm::MCSubtargetInfo> subtargetInfo(
      target->createMCSubtargetInfo(triple, "", extensions));
  ASSERT_NE(subtargetInfo, nullptr) << "Failed to create LLVM subtarget info";

// For LLVM versions 13+, MC subtarget info is needed to create context and
// object file info
#if SIMENG_LLVM_VERSION > 12
  llvm::MCContext context(llvm::Triple(triple), asmInfo.get(), regInfo.get(),
                          subtargetInfo.get(), &srcMgr, &options, false, "");

  objectFileInfo.initMCObjectFileInfo(context, false, false);
  context.setObjectFileInfo(&objectFileInfo);
#endif

  // Create MC instruction info
  std::unique_ptr<llvm::MCInstrInfo> instrInfo(target->createMCInstrInfo());
  ASSERT_NE(instrInfo, nullptr) << "Failed to create LLVM instruction info";

  // Create MC asm backend
  std::unique_ptr<llvm::MCAsmBackend> asmBackend(
      target->createMCAsmBackend(*subtargetInfo, *regInfo, options));
  ASSERT_NE(asmBackend, nullptr) << "Failed to create LLVM asm backend";

  // Create MC code emitter
#if SIMENG_LLVM_VERSION < 15
  std::unique_ptr<llvm::MCCodeEmitter> codeEmitter(
      target->createMCCodeEmitter(*instrInfo, *regInfo, context));
#else
  std::unique_ptr<llvm::MCCodeEmitter> codeEmitter(
      target->createMCCodeEmitter(*instrInfo, context));
#endif
  ASSERT_NE(codeEmitter, nullptr) << "Failed to create LLVM code emitter";

  // Create MC object writer
  llvm::SmallVector<char, 1024> objectStreamData;
  llvm::raw_svector_ostream objectStream(objectStreamData);
  std::unique_ptr<llvm::MCObjectWriter> objectWriter =
      asmBackend->createObjectWriter(objectStream);
  ASSERT_NE(objectWriter, nullptr) << "Failed to create LLVM object writer";

  // Create MC object streamer
  std::unique_ptr<llvm::MCStreamer> objectStreamer(
      target->createMCObjectStreamer(
          llvm::Triple(triple), context, std::move(asmBackend),
          std::move(objectWriter), std::move(codeEmitter), *subtargetInfo,
          options.MCRelaxAll, options.MCIncrementalLinkerCompatible, false));
  ASSERT_NE(objectStreamer, nullptr) << "Failed to create LLVM object streamer";

  // Create MC asm parser
  std::unique_ptr<llvm::MCAsmParser> asmParser(
      llvm::createMCAsmParser(srcMgr, context, *objectStreamer, *asmInfo));
  ASSERT_NE(asmParser, nullptr) << "Failed to create LLVM asm parser";

  // Create MC target asm parser
  std::unique_ptr<llvm::MCTargetAsmParser> targetAsmParser(
      target->createMCAsmParser(*subtargetInfo, *asmParser, *instrInfo,
                                options));
  ASSERT_NE(asmParser, nullptr) << "Failed to create LLVM target asm parser";
  asmParser->setTargetParser(*targetAsmParser);

  // Run asm parser to generate assembled object code
  ASSERT_FALSE(asmParser->Run(false));

  // Create ELF object from output
  llvm::StringRef objectData = objectStream.str();
#if SIMENG_LLVM_VERSION < 15
  auto elfOrErr = llvm::object::ELFFile<
      llvm::object::ELFType<llvm::support::little, true>>::create(objectData);
#else
  auto elfOrErr =
      llvm::object::ELFFile<llvm::object::ELFType<llvm::endianness::little,
                                                  true>>::create(objectData);
#endif
  ASSERT_FALSE(elfOrErr.takeError()) << "Failed to load ELF object";
  auto& elf = *elfOrErr;

  // Get handle to .text section
  auto textOrErr = elf.getSection(2);
  ASSERT_FALSE(textOrErr.takeError()) << "Failed to find .text section";
  auto& text = *textOrErr;

  // Get reference to .text section data
#if SIMENG_LLVM_VERSION < 12
  auto textDataOrErr = elf.getSectionContents(text);
#else
  auto textDataOrErr = elf.getSectionContents(*text);
#endif
  ASSERT_FALSE(textDataOrErr.takeError()) << "Failed to get .text contents";
  llvm::ArrayRef<uint8_t> textData = *textDataOrErr;

  // Make copy of .text section data
  codeSize_ = textData.size();
  if (code_) delete[] code_;
  code_ = new uint8_t[codeSize_];
  std::copy(textData.begin(), textData.end(), code_);
}
