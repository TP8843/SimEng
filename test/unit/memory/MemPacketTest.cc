#include <memory>
#include <vector>

#include "gtest/gtest.h"
#include "simeng/memory/MemPacket.hh"

using simeng::memory::MemPacket;

namespace {
TEST(MemPacketTest, CreateReadRequest) {
  std::unique_ptr<MemPacket> packet =
      MemPacket::createReadRequest(1, 2, 3, 4, 5);

  EXPECT_TRUE(packet->isRequest());
  EXPECT_TRUE(packet->isRead());
  EXPECT_FALSE(packet->isWrite());

  EXPECT_EQ(packet->vaddr_, 1);
  EXPECT_EQ(packet->size_, 2);
  EXPECT_EQ(packet->insnSeqId_, 3);
  EXPECT_EQ(packet->packetOrderId_, 4);
  EXPECT_EQ(packet->tid_, 5);
  EXPECT_EQ(packet->payload().size(), 0);

  EXPECT_FALSE(packet->isFaulty());
  EXPECT_FALSE(packet->isInstrRead());
  EXPECT_FALSE(packet->isUntimed());
  EXPECT_FALSE(packet->ignore());
  EXPECT_FALSE(packet->isFromSystem());
  EXPECT_FALSE(packet->isAtomic());
  EXPECT_FALSE(packet->isPrefetch());
  EXPECT_FALSE(packet->hasPayload());
  EXPECT_FALSE(packet->isStoreAddr());
  EXPECT_FALSE(packet->isStoreData());
  EXPECT_FALSE(packet->hasFailed());
}

TEST(MemPacketTest, CreateWriteRequest) {
  std::unique_ptr<MemPacket> packet =
      MemPacket::createWriteRequest(1, 2, 3, 4, 5, std::vector<char>(10, 'X'));

  EXPECT_TRUE(packet->isRequest());
  EXPECT_FALSE(packet->isRead());
  EXPECT_TRUE(packet->isWrite());

  EXPECT_EQ(packet->vaddr_, 1);
  EXPECT_EQ(packet->size_, 2);
  EXPECT_EQ(packet->insnSeqId_, 3);
  EXPECT_EQ(packet->packetOrderId_, 4);
  EXPECT_EQ(packet->tid_, 5);
  EXPECT_EQ(packet->payload().size(), 10);
  EXPECT_EQ(packet->payload(), std::vector<char>(10, 'X'));

  EXPECT_FALSE(packet->isFaulty());
  EXPECT_FALSE(packet->isInstrRead());
  EXPECT_FALSE(packet->isUntimed());
  EXPECT_FALSE(packet->ignore());
  EXPECT_FALSE(packet->isFromSystem());
  EXPECT_FALSE(packet->isAtomic());
  EXPECT_FALSE(packet->isPrefetch());
  EXPECT_TRUE(packet->hasPayload());
  EXPECT_FALSE(packet->isStoreAddr());
  EXPECT_FALSE(packet->isStoreData());
  EXPECT_FALSE(packet->hasFailed());
}

TEST(MemPacketTest, TopByteMasked) {
  std::unique_ptr<MemPacket> packet =
      MemPacket::createReadRequest(0xAB00000000001234, 1, 1, 1, 1);
  EXPECT_EQ(packet->vaddr_, 0x0000000000001234);
}

TEST(MemPacketTest, TurnIntoReadResponse) {
  std::unique_ptr<MemPacket> packet =
      MemPacket::createReadRequest(1, 2, 3, 4, 5);

  packet->turnIntoReadResponse(std::vector<char>(10, 'X'));
  EXPECT_TRUE(packet->isResponse());
  EXPECT_TRUE(packet->isRead());
  EXPECT_FALSE(packet->isWrite());

  EXPECT_EQ(packet->vaddr_, 1);
  EXPECT_EQ(packet->size_, 2);
  EXPECT_EQ(packet->insnSeqId_, 3);
  EXPECT_EQ(packet->packetOrderId_, 4);
  EXPECT_EQ(packet->tid_, 5);

  EXPECT_EQ(packet->payload().size(), 10);
  EXPECT_EQ(packet->payload(), std::vector<char>(10, 'X'));
  EXPECT_TRUE(packet->hasPayload());
}

TEST(MemPacketTest, TurnIntoWriteResponse) {
  std::unique_ptr<MemPacket> packet =
      MemPacket::createWriteRequest(1, 2, 3, 4, 5, std::vector<char>(10, 'X'));

  packet->turnIntoWriteResponse();
  EXPECT_TRUE(packet->isResponse());
  EXPECT_FALSE(packet->isRead());
  EXPECT_TRUE(packet->isWrite());

  EXPECT_EQ(packet->vaddr_, 1);
  EXPECT_EQ(packet->size_, 2);
  EXPECT_EQ(packet->insnSeqId_, 3);
  EXPECT_EQ(packet->packetOrderId_, 4);
  EXPECT_EQ(packet->tid_, 5);

  // Write response keeps its payload
  EXPECT_EQ(packet->payload().size(), 10);
  EXPECT_EQ(packet->payload(), std::vector<char>(10, 'X'));
  EXPECT_TRUE(packet->hasPayload());
}

TEST(MemPacketTest, ResponseKeepsFlags) {
  std::unique_ptr<MemPacket> packet =
      MemPacket::createReadRequest(1, 2, 3, 4, 5);

  packet->markAsInstrRead();
  EXPECT_TRUE(packet->isInstrRead());

  packet->markAsUntimed();
  EXPECT_TRUE(packet->isUntimed());

  packet->markAsFromSystem();
  EXPECT_TRUE(packet->isFromSystem());

  packet->markAsIgnored();
  EXPECT_TRUE(packet->ignore());

  packet->turnIntoReadResponse(std::vector<char>(10, 'X'));

  EXPECT_TRUE(packet->isInstrRead());
  EXPECT_TRUE(packet->isUntimed());
  EXPECT_TRUE(packet->isFromSystem());
  EXPECT_TRUE(packet->ignore());
}

TEST(MemPacketTest, MarkFlags) {
  struct Flag {
    void (MemPacket::*mark)();
    bool (MemPacket::*isSet)() const;
    const char* name;
  };

  std::vector<Flag> flags = {
      {&MemPacket::markAsInstrRead, &MemPacket::isInstrRead, "instrRead"},
      {&MemPacket::markAsStoreAddr, &MemPacket::isStoreAddr, "storeAddr"},
      {&MemPacket::markAsStoreData, &MemPacket::isStoreData, "storeData"},
      {&MemPacket::markAsFailed, &MemPacket::hasFailed, "failed"},
      {&MemPacket::markAsAtomic, &MemPacket::isAtomic, "atomic"},
      {&MemPacket::markAsPrefetch, &MemPacket::isPrefetch, "prefetch"},
      {&MemPacket::markAsUntimed, &MemPacket::isUntimed, "untimed"},
      {&MemPacket::markAsFromSystem, &MemPacket::isFromSystem, "fromSystem"},
      {&MemPacket::markAsIgnored, &MemPacket::ignore, "ignored"},
      {&MemPacket::markAsFaulty, &MemPacket::isFaulty, "faulty"},
  };
  for (const Flag& flag : flags) {
    auto packet = MemPacket::createReadRequest(1, 2, 3, 4, 5);
    (packet.get()->*flag.mark)();
    EXPECT_TRUE((packet.get()->*flag.isSet)());

    // Only the marked flag is set
    for (const Flag& otherFlag : flags) {
      EXPECT_EQ((packet.get()->*otherFlag.isSet)(), &flag == &otherFlag)
          << "marked " << flag.name << " but " << otherFlag.name << " is set";
    }

    // Packet type bits untouched
    EXPECT_TRUE(packet->isRequest());
    EXPECT_TRUE(packet->isRead());
    EXPECT_FALSE(packet->hasPayload());
  }
}

TEST(MemPacketTest, WrongConversionsExit) {
  EXPECT_EXIT(
      MemPacket::createReadRequest(1, 2, 3, 4, 5)->turnIntoWriteResponse(),
      ::testing::ExitedWithCode(1),
      "Only MemPackets of type Write Request can be changed into Write "
      "Response");

  EXPECT_EXIT(
      MemPacket::createWriteRequest(1, 2, 3, 4, 5, std::vector<char>())
          ->turnIntoReadResponse(std::vector<char>()),
      ::testing::ExitedWithCode(1),
      "Only MemPackets of type Read Request can be changed into Read Response");

  EXPECT_EXIT(
      {
        auto packet =
            MemPacket::createWriteRequest(1, 2, 3, 4, 5, std::vector<char>());
        packet->turnIntoWriteResponse();
        packet->turnIntoWriteResponse();
      },
      ::testing::ExitedWithCode(1),
      "Only MemPackets of type Write Request can be changed into Write "
      "Response");

  EXPECT_EXIT(
      {
        auto packet = MemPacket::createReadRequest(1, 2, 3, 4, 5);
        packet->turnIntoReadResponse(std::vector<char>());
        packet->turnIntoReadResponse(std::vector<char>());
      },
      ::testing::ExitedWithCode(1),
      "Only MemPackets of type Read Request can be changed into Read Response");

  EXPECT_EXIT(
      {
        auto packet =
            MemPacket::createWriteRequest(1, 2, 3, 4, 5, std::vector<char>());
        packet->turnIntoWriteResponse();
        packet->turnIntoReadResponse(std::vector<char>());
      },
      ::testing::ExitedWithCode(1),
      "Only MemPackets of type Read Request can be changed into Read Response");

  EXPECT_EXIT(
      {
        auto packet = MemPacket::createReadRequest(1, 2, 3, 4, 5);
        packet->turnIntoReadResponse(std::vector<char>());
        packet->turnIntoWriteResponse();
      },
      ::testing::ExitedWithCode(1),
      "Only MemPackets of type Write Request can be changed into Write "
      "Response");
}
}  // namespace