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

// Minimized regression tests for PDPI issues found by coverage-guided
// FuzzTest. Tests are DISABLED_ because they fail at HEAD; run with
// --gunit_also_run_disabled_tests to reproduce.

#include <string>

#include "absl/status/statusor.h"
#include "gtest/gtest.h"
#include "p4/v1/p4runtime.pb.h"
#include "p4_pdpi/ir.h"
#include "p4_pdpi/ir.pb.h"
#include "p4_pdpi/ir_utils.h"
#include "p4_pdpi/test_p4info.h"

namespace pdpi {
namespace {

// PrefixLenToMask on a non-byte-aligned field always sets every bit of the
// partial most-significant byte, so prefix lengths shorter than
// (bitwidth % 8) produce a mask that is too wide.
TEST(FuzzRegressionTest, DISABLED_PrefixLenToMaskShortPrefixOnUnalignedField) {
  absl::StatusOr<std::string> mask = PrefixLenToMask(2, 12);
  ASSERT_TRUE(mask.ok()) << mask.status();
  // Top 2 of 12 bits: 0b1100'0000'0000 = 0x0c00.
  EXPECT_EQ(*mask, std::string("\x0c\x00", 2));
}

// Negative prefix lengths pass the `prefix_len > bitwidth` check.
TEST(FuzzRegressionTest, DISABLED_PrefixLenToMaskRejectsNegativePrefix) {
  EXPECT_FALSE(PrefixLenToMask(-1, 32).ok());
}

// PiTableEntryToIr accepts a negative (int32) LPM prefix_len, which then makes
// IrTableEntryToPi fail ("Prefix length 4294967295 is greater than
// bitwidth"). Reproduces the fuzz finding on the PDPI test P4Info.
TEST(FuzzRegressionTest, DISABLED_PiLpmNegativePrefixLenIsRejected) {
  const IrP4Info& info = GetTestIrP4Info();
  const IrTableDefinition& table = info.tables_by_name().at("lpm1_table");
  p4::v1::TableEntry pi;
  pi.set_table_id(table.preamble().id());
  auto* match = pi.add_match();
  match->set_field_id(
      table.match_fields_by_name().at("ipv4").match_field().id());
  match->mutable_lpm()->set_value(std::string("\x00", 1));
  match->mutable_lpm()->set_prefix_len(-1);
  ASSERT_FALSE(table.entry_actions().empty());
  const IrActionDefinition& action = table.entry_actions(0).action();
  pi.mutable_action()->mutable_action()->set_action_id(action.preamble().id());
  for (const auto& [id, param] : action.params_by_id()) {
    auto* p = pi.mutable_action()->mutable_action()->add_params();
    p->set_param_id(id);
    p->set_value(std::string("\x01", 1));
  }
  absl::StatusOr<IrTableEntry> ir = PiTableEntryToIr(info, pi);
  if (ir.ok()) {
    absl::StatusOr<p4::v1::TableEntry> back = IrTableEntryToPi(info, *ir);
    ADD_FAILURE() << "PiTableEntryToIr accepted prefix_len=-1; "
                  << "IrTableEntryToPi(ir) = " << back.status() << "\nIR:\n"
                  << ir->DebugString();
  }
}

}  // namespace
}  // namespace pdpi
