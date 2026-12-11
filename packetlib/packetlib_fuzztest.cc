// Copyright 2026 Google LLC
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//      http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

// Coverage-guided FuzzTest properties for packetlib. These complement the
// random (non-coverage-guided) `packetlib_fuzzer_test.cc` by letting the
// fuzzing engine steer towards new parser branches.

#include <string>
#include <tuple>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/escaping.h"
#include "absl/strings/numbers.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "gtest/gtest.h"
#include "packetlib/packetlib.h"
#include "packetlib/packetlib.pb.h"
#include "testing/fuzzing/fuzztest.h"

namespace packetlib {
namespace {

std::string Hex(absl::string_view bytes) {
  return absl::BytesToHexString(bytes);
}

// Seeds: Ethernet headers with each supported ethertype so the engine starts
// beyond the first header.
std::vector<std::tuple<std::string>> EthernetSeeds() {
  std::vector<std::tuple<std::string>> seeds;
  const std::string eth = std::string("\x00\x11\x22\x33\x44\x55", 6) +
                          std::string("\x66\x77\x88\x99\xaa\xbb", 6);
  for (absl::string_view ethertype :
       {absl::string_view("\x08\x00", 2), absl::string_view("\x86\xdd", 2),
        absl::string_view("\x08\x06", 2), absl::string_view("\x81\x00", 2),
        absl::string_view("\x88\xf7", 2), absl::string_view("\x88\xa8", 2)}) {
    std::string seed = absl::StrCat(eth, ethertype);
    seed.resize(seed.size() + 64, '\0');
    // Make IPv4 seed start with version 4 / IHL 5, IPv6 with version 6.
    if (ethertype == absl::string_view("\x08\x00", 2)) seed[14] = 0x45;
    if (ethertype == absl::string_view("\x86\xdd", 2)) seed[14] = 0x60;
    seeds.push_back({seed});
  }
  return seeds;
}

// Known finding F-PKT-1 (suppressed so fuzzing can find other classes):
// ValidatePacket accepts an Ethernet frame whose ethertype is an IEEE 802.3
// length (<= 1500) with < 46 payload bytes, but SerializePacket pads it first
// and then rejects it because the length no longer matches.
bool IsKnownShort8023Frame(const Packet& packet) {
  if (packet.headers().empty() || !packet.headers(0).has_ethernet_header()) {
    return false;
  }
  absl::StatusOr<int> payload = PacketSizeInBytes(packet, 1);
  const std::string& et = packet.headers(0).ethernet_header().ethertype();
  int ethertype = 0;
  if (!absl::SimpleHexAtoi(et, &ethertype)) return false;
  return ethertype <= 1500 && payload.ok() && *payload < 46;
}

// Property 1 (documented guarantee 2): parsing is loss-less.
// Property 2 (documented guarantee 1): reasons_invalid empty => Validate ok.
// Property 3: PacketSizeInBits agrees with the input length.
// Property 4: a packet that validates serializes back to the same bytes.
void ParseIsLosslessAndConsistent(const std::string& bytes) {
  Packet packet = ParsePacket(bytes);
  absl::StatusOr<std::string> raw = RawSerializePacket(packet);
  ASSERT_TRUE(raw.ok()) << raw.status() << "\ninput=" << Hex(bytes)
                        << "\nparsed=" << packet.DebugString();
  EXPECT_EQ(Hex(*raw), Hex(bytes)) << "parsed=" << packet.DebugString();

  absl::StatusOr<int> bits = PacketSizeInBits(packet);
  ASSERT_TRUE(bits.ok()) << bits.status();
  EXPECT_EQ(*bits, static_cast<int>(bytes.size()) * 8);

  absl::Status valid = ValidatePacket(packet);
  if (packet.reasons_invalid().empty()) {
    EXPECT_TRUE(valid.ok()) << valid << "\ninput=" << Hex(bytes)
                            << "\nparsed=" << packet.DebugString();
  }
  if (valid.ok() && !IsKnownShort8023Frame(packet)) {
    absl::StatusOr<std::string> serialized = SerializePacket(packet);
    ASSERT_TRUE(serialized.ok())
        << "ValidatePacket ok but SerializePacket failed: "
        << serialized.status() << "\ninput=" << Hex(bytes);
    EXPECT_EQ(Hex(*serialized), Hex(bytes));
  }
}
FUZZ_TEST(PacketlibFuzzTest, ParseIsLosslessAndConsistent)
    .WithDomains(fuzztest::Arbitrary<std::string>().WithMaxSize(512))
    .WithSeeds(EthernetSeeds);

// Same as above but starting at every header type packetlib can begin with.
void ParseFromAnyFirstHeaderIsLossless(const std::string& bytes,
                                       int header_case) {
  Packet packet =
      ParsePacket(bytes, static_cast<Header::HeaderCase>(header_case));
  absl::StatusOr<std::string> raw = RawSerializePacket(packet);
  ASSERT_TRUE(raw.ok()) << raw.status() << "\nfirst_header=" << header_case
                        << "\ninput=" << Hex(bytes);
  EXPECT_EQ(Hex(*raw), Hex(bytes))
      << "first_header=" << header_case << "\nparsed=" << packet.DebugString();
}
FUZZ_TEST(PacketlibFuzzTest, ParseFromAnyFirstHeaderIsLossless)
    .WithDomains(fuzztest::Arbitrary<std::string>().WithMaxSize(512),
                 fuzztest::InRange<int>(1, Header::kFalconBhHeader));

// Property 5 (Packet -> bytes -> Packet round trip): take a parsed packet,
// let packetlib pad it and fill computed fields; if SerializePacket succeeds,
// re-parsing must yield a valid packet equal to the (padded, completed) one.
void SerializeThenParseRoundTrips(const std::string& bytes,
                                  bool recompute_all) {
  Packet packet = ParsePacket(bytes);
  if (packet.headers().empty()) return;
  if (recompute_all) {
    if (!PadPacketToMinimumSize(packet).ok()) return;
    if (!UpdateAllComputedFields(packet).ok()) return;
  }
  absl::StatusOr<std::string> serialized = SerializePacket(packet);
  if (!serialized.ok()) return;
  Packet reparsed = ParsePacket(*serialized);
  EXPECT_TRUE(reparsed.reasons_invalid().empty())
      << "SerializePacket produced bytes that re-parse as invalid:\n"
      << reparsed.DebugString() << "\nfrom input=" << Hex(bytes);
  // Compare re-serialized bytes so equivalent representations (e.g.
  // uninterpreted_options "0x" vs unset) are treated as equal.
  absl::StatusOr<std::string> reserialized = RawSerializePacket(reparsed);
  ASSERT_TRUE(reserialized.ok()) << reserialized.status();
  EXPECT_EQ(Hex(*reserialized), Hex(*serialized)) << "input=" << Hex(bytes);
  absl::StatusOr<std::string> serialized_again = SerializePacket(reparsed);
  ASSERT_TRUE(serialized_again.ok())
      << "re-parsed packet no longer serializes: " << serialized_again.status()
      << "\ninput=" << Hex(bytes);
  EXPECT_EQ(Hex(*serialized_again), Hex(*serialized));
}
FUZZ_TEST(PacketlibFuzzTest, SerializeThenParseRoundTrips)
    .WithDomains(fuzztest::Arbitrary<std::string>().WithMaxSize(512),
                 fuzztest::Arbitrary<bool>())
    .WithSeeds([] {
      std::vector<std::tuple<std::string, bool>> seeds;
      for (const auto& [s] : EthernetSeeds()) seeds.push_back({s, true});
      return seeds;
    });

// Minimized reproducer for F-PKT-1 (fails at HEAD; run with
// --gunit_also_run_disabled_tests). 14-byte Ethernet frame, ethertype 0x0000.
TEST(PacketlibFuzzRegressionTest,
     DISABLED_Short8023FrameValidButUnserializable) {
  const std::string bytes(
      "\x00\x40\x10\x55\x51\x55\x00\x00\x00\x00\x00\x00"
      "\x00\x00",
      14);
  Packet packet = ParsePacket(bytes);
  ASSERT_TRUE(ValidatePacket(packet).ok());
  EXPECT_TRUE(SerializePacket(packet).ok()) << SerializePacket(packet).status();
}

// Minimized reproducer for F-PKT-2 (aborts at HEAD; run alone with
// --gunit_also_run_disabled_tests). A packet whose first header is a
// HopByHopOptions header followed by ICMP makes FindPrecedingIpHeader return
// -1, and PacketInvalidReasons then calls packet.headers(-1) (out of bounds).
TEST(PacketlibFuzzRegressionTest, DISABLED_HopByHopFirstHeaderOutOfBounds) {
  const std::string bytes(":\000\000\000\000GGGGGGGGG\000\000\000", 17);
  Packet packet = ParsePacket(bytes, Header::kHopByHopOptionsHeader);
  EXPECT_FALSE(packet.headers().empty());
}

}  // namespace
}  // namespace packetlib
