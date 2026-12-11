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

// Coverage-guided FuzzTest properties for the text parsers that PDPI uses to
// translate IR values (IPv4/IPv6/MAC/prefix/hex strings) into P4Runtime bytes.

#include <bitset>
#include <cstdint>
#include <string>

#include "absl/status/statusor.h"
#include "absl/strings/escaping.h"
#include "gtest/gtest.h"
#include "netaddr/ip_address.h"
#include "netaddr/ip_prefix.h"
#include "netaddr/ipv4_address.h"
#include "netaddr/ipv6_address.h"
#include "netaddr/mac_address.h"
#include "string_encodings/byte_string.h"
#include "string_encodings/hex_string.h"
#include "testing/fuzzing/fuzztest.h"

namespace netaddr {
namespace {

// Text -> address -> text -> address must be a fixpoint, and the address must
// survive byte/hex encodings.
template <typename T>
void CheckAddressText(const std::string& text) {
  absl::StatusOr<T> addr = T::OfString(text);
  if (!addr.ok()) return;
  std::string canonical = addr->ToString();
  absl::StatusOr<T> again = T::OfString(canonical);
  ASSERT_TRUE(again.ok()) << "OfString accepted '" << absl::CHexEscape(text)
                          << "' but rejects its own ToString '" << canonical
                          << "': " << again.status();
  EXPECT_EQ(*again, *addr) << "text='" << absl::CHexEscape(text) << "'";
  EXPECT_EQ(again->ToString(), canonical);

  absl::StatusOr<T> from_bytes = T::OfByteString(addr->ToPaddedByteString());
  ASSERT_TRUE(from_bytes.ok()) << from_bytes.status();
  EXPECT_EQ(*from_bytes, *addr);
  absl::StatusOr<T> from_p4rt = T::OfByteString(addr->ToP4RuntimeByteString());
  ASSERT_TRUE(from_p4rt.ok()) << from_p4rt.status();
  EXPECT_EQ(*from_p4rt, *addr);
  absl::StatusOr<T> from_hex = T::OfHexString(addr->ToHexString());
  ASSERT_TRUE(from_hex.ok()) << from_hex.status();
  EXPECT_EQ(*from_hex, *addr);
}

void Ipv4TextRoundTrips(const std::string& text) {
  CheckAddressText<Ipv4Address>(text);
}
FUZZ_TEST(NetaddrFuzzTest, Ipv4TextRoundTrips)
    .WithDomains(fuzztest::Arbitrary<std::string>().WithMaxSize(64))
    .WithSeeds({{"10.0.0.1"}, {"255.255.255.255"}, {"0.0.0.0"}, {"01.2.3.4"}});

void Ipv6TextRoundTrips(const std::string& text) {
  CheckAddressText<Ipv6Address>(text);
}
FUZZ_TEST(NetaddrFuzzTest, Ipv6TextRoundTrips)
    .WithDomains(fuzztest::Arbitrary<std::string>().WithMaxSize(80))
    .WithSeeds({{"::"},
                {"::1"},
                {"2001:db8::1"},
                {"fe80::1:2:3:4"},
                {"::ffff:10.0.0.1"},
                {"1:2:3:4:5:6:7:8"}});

void MacTextRoundTrips(const std::string& text) {
  CheckAddressText<MacAddress>(text);
}
FUZZ_TEST(NetaddrFuzzTest, MacTextRoundTrips)
    .WithDomains(fuzztest::Arbitrary<std::string>().WithMaxSize(40))
    .WithSeeds({{"00:11:22:33:44:55"}, {"ff:ff:ff:ff:ff:ff"}, {"0:1:2:3:4:5"}});

// Byte-level address constructors agree with text.
void Ipv6BytesRoundTrip(const std::string& bytes16) {
  absl::StatusOr<Ipv6Address> a = Ipv6Address::OfByteString(bytes16);
  if (!a.ok()) return;
  CheckAddressText<Ipv6Address>(a->ToString());
  absl::StatusOr<MacAddress> mac = MacAddress::OfLinkLocalIpv6Address(*a);
  if (mac.ok()) {
    // Generating the link-local address back from the MAC must give the same
    // address for link-local inputs.
    EXPECT_EQ(mac->ToLinkLocalIpv6Address(), *a)
        << "ipv6=" << a->ToString() << " mac=" << mac->ToString();
  }
}
FUZZ_TEST(NetaddrFuzzTest, Ipv6BytesRoundTrip)
    .WithDomains(
        fuzztest::Arbitrary<std::string>().WithMinSize(1).WithMaxSize(17));

void IpAddressAndPrefixTextRoundTrips(const std::string& text) {
  absl::StatusOr<IpAddress> ip = IpAddress::OfString(text);
  if (ip.ok()) {
    absl::StatusOr<IpAddress> again = IpAddress::OfString(ip->ToString());
    ASSERT_TRUE(again.ok()) << again.status();
    EXPECT_EQ(*again, *ip);
  }
  absl::StatusOr<IpPrefix> prefix = IpPrefix::OfString(text);
  if (prefix.ok()) {
    std::string canonical = prefix->ToString();
    absl::StatusOr<IpPrefix> again = IpPrefix::OfString(canonical);
    ASSERT_TRUE(again.ok())
        << "IpPrefix::OfString accepted '" << absl::CHexEscape(text)
        << "' but rejects its ToString '" << canonical
        << "': " << again.status();
    EXPECT_EQ(*again, *prefix);
    EXPECT_EQ(again->ToString(), canonical);
  }
}
FUZZ_TEST(NetaddrFuzzTest, IpAddressAndPrefixTextRoundTrips)
    .WithDomains(fuzztest::Arbitrary<std::string>().WithMaxSize(80))
    .WithSeeds({{"10.0.0.0/8"},
                {"2001:db8::/32"},
                {"::/0"},
                {"10.1.2.3/33"},
                {"1.2.3.4"}});

// string_encodings: hex <-> bytes and P4RT canonical byte strings.
void HexByteStringRoundTrips(const std::string& bytes) {
  // ByteStringToBitset requires a non-empty input.
  if (bytes.empty()) return;
  std::string hex = string_encodings::ByteStringToHexString(bytes);
  absl::StatusOr<std::string> back =
      string_encodings::HexStringToByteString(hex);
  ASSERT_TRUE(back.ok()) << back.status() << " hex=" << hex;
  EXPECT_EQ(absl::BytesToHexString(*back), absl::BytesToHexString(bytes));
  std::string canon = string_encodings::ByteStringToP4runtimeByteString(bytes);
  EXPECT_EQ(string_encodings::ByteStringToP4runtimeByteString(canon), canon);
  if (bytes.size() <= 16) {
    absl::StatusOr<std::bitset<128>> bits =
        string_encodings::ByteStringToBitset<128>(bytes);
    ASSERT_TRUE(bits.ok()) << bits.status();
    absl::StatusOr<std::bitset<128>> bits2 =
        string_encodings::ByteStringToBitset<128>(canon);
    ASSERT_TRUE(bits2.ok()) << bits2.status();
    EXPECT_EQ(*bits, *bits2);
  }
}
FUZZ_TEST(StringEncodingsFuzzTest, HexByteStringRoundTrips)
    .WithDomains(fuzztest::Arbitrary<std::string>().WithMaxSize(40));

void HexTextParsersAgree(const std::string& text) {
  absl::StatusOr<std::string> bytes =
      string_encodings::HexStringToByteString(text);
  absl::StatusOr<std::bitset<64>> bits =
      string_encodings::HexStringToBitset<64>(text);
  absl::StatusOr<uint64_t> u64 = string_encodings::HexStringToUint64(text);
  if (bits.ok() && u64.ok()) {
    EXPECT_EQ(bits->to_ullong(), *u64) << "text=" << absl::CHexEscape(text);
  }
  if (bits.ok()) {
    std::string hex = string_encodings::BitsetToHexString<64>(*bits);
    absl::StatusOr<std::bitset<64>> again =
        string_encodings::HexStringToBitset<64>(hex);
    ASSERT_TRUE(again.ok()) << again.status() << " hex=" << hex;
    EXPECT_EQ(*again, *bits);
  }
  (void)bytes;
}
FUZZ_TEST(StringEncodingsFuzzTest, HexTextParsersAgree)
    .WithDomains(fuzztest::Arbitrary<std::string>().WithMaxSize(40))
    .WithSeeds({{"0x0"}, {"0xffffffffffffffff"}, {"0x1"}, {"0X00ab"}});

}  // namespace
}  // namespace netaddr
