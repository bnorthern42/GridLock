/**
 * @file test_editor_core.cpp
 * @brief Zero-Qt C++23 headless unit tests for `src/core/editor/` (`PieceTable`, `SelectionSet`,
 *        `EditHistory`, `AnchorStore`, and `BufferEngine`).
 */

#include "../../src/core/editor/AnchorStore.hpp"
#include "../../src/core/editor/BufferEngine.hpp"
#include "../../src/core/editor/EditHistory.hpp"
#include "../../src/core/editor/PieceTable.hpp"
#include "../../src/core/editor/SelectionSet.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using namespace gridlock::core::editor;

struct TestContext {
  int failures = 0;
  const char* current_test = "";
};

#define EXPECT_TRUE(ctx, cond)                                                               \
  do {                                                                                       \
    if (!(cond)) {                                                                           \
      std::fprintf(stderr, "[FAIL] %s:%d (%s): expected true: %s\n", __FILE__, __LINE__,     \
                   (ctx).current_test, #cond);                                               \
      ++(ctx).failures;                                                                      \
      return;                                                                                \
    }                                                                                        \
  } while (false)

#define EXPECT_EQ(ctx, actual, expected)                                                     \
  do {                                                                                       \
    const auto& _act = (actual);                                                             \
    const auto& _exp = (expected);                                                           \
    if (!(_act == _exp)) {                                                                   \
      std::ostringstream _oss;                                                               \
      _oss << "expected (" << #actual << " == " << #expected << ")";                         \
      std::fprintf(stderr, "[FAIL] %s:%d (%s): %s\n", __FILE__, __LINE__,                    \
                   (ctx).current_test, _oss.str().c_str());                                  \
      ++(ctx).failures;                                                                      \
      return;                                                                                \
    }                                                                                        \
  } while (false)

void testPieceTableSplitsLinesAndCrlf(TestContext& ctx) {
  PieceTable empty;
  EXPECT_EQ(ctx, empty.byte_length(), size_t{0});
  EXPECT_EQ(ctx, empty.line_count(), size_t{1});
  EXPECT_EQ(ctx, empty.line_range(0), (LineRange{0, 0, 0}));
  EXPECT_EQ(ctx, empty.line_text(0), std::string(""));

  PieceTable pt("int main() {\n  return 0;\n}");
  EXPECT_EQ(ctx, pt.line_count(), size_t{3});
  EXPECT_EQ(ctx, pt.line_text(0), std::string("int main() {"));
  EXPECT_EQ(ctx, pt.line_text(1), std::string("  return 0;"));
  EXPECT_EQ(ctx, pt.line_text(2), std::string("}"));

  // Split middle piece by inserting a comment line, then erase across piece boundaries.
  const size_t line1_start = pt.line_range(1).start_byte;
  pt.insert(line1_start, "  // mpi init\n");
  EXPECT_EQ(ctx, pt.line_count(), size_t{4});
  EXPECT_EQ(ctx, pt.line_text(1), std::string("  // mpi init"));
  EXPECT_EQ(ctx, pt.line_text(2), std::string("  return 0;"));

  // Erase spanning from original piece 0 across inserted piece into original piece 2.
  const size_t brace_pos = pt.text().find('{');
  const size_t ret_pos = pt.text().find("return");
  pt.erase(brace_pos + 1, ret_pos - (brace_pos + 1));
  EXPECT_EQ(ctx, pt.text(), std::string("int main() {return 0;\n}"));
  EXPECT_EQ(ctx, pt.line_count(), size_t{2});

  // CRLF handling, including \r and \n split across two distinct pieces!
  PieceTable crlf("alpha\r\nbeta\r\ngamma");
  EXPECT_EQ(ctx, crlf.line_count(), size_t{3});
  EXPECT_EQ(ctx, crlf.line_text(0), std::string("alpha"));
  EXPECT_EQ(ctx, crlf.line_range(0), (LineRange{0, 5, 7}));
  EXPECT_EQ(ctx, crlf.line_text(1), std::string("beta"));
  EXPECT_EQ(ctx, crlf.line_range(1), (LineRange{7, 11, 13}));
  EXPECT_EQ(ctx, crlf.line_text(2), std::string("gamma"));

  PieceTable split_crlf("line1\r");
  split_crlf.insert(split_crlf.byte_length(), "\nline2\r\n");
  EXPECT_EQ(ctx, split_crlf.line_count(), size_t{3});
  EXPECT_EQ(ctx, split_crlf.line_text(0), std::string("line1"));
  EXPECT_EQ(ctx, split_crlf.line_range(0), (LineRange{0, 5, 7}));
  EXPECT_EQ(ctx, split_crlf.line_text(1), std::string("line2"));
  EXPECT_EQ(ctx, split_crlf.line_text(2), std::string(""));
}

void testPieceTableUtf8BoundariesAndSnapshotConcurrency(TestContext& ctx) {
  // 'é' (2B: C3 A9), '€' (3B: E2 82 AC), '🚀' (4B: F0 9F 9A 80)
  const std::string sample = "aé€🚀z";
  EXPECT_EQ(ctx, sample.size(), size_t{1 + 2 + 3 + 4 + 1});

  PieceTable pt(sample);
  EXPECT_TRUE(ctx, pt.is_char_boundary(0));
  EXPECT_TRUE(ctx, pt.is_char_boundary(1));
  EXPECT_TRUE(ctx, !pt.is_char_boundary(2));
  EXPECT_TRUE(ctx, pt.is_char_boundary(3));
  EXPECT_TRUE(ctx, !pt.is_char_boundary(4));
  EXPECT_TRUE(ctx, !pt.is_char_boundary(5));
  EXPECT_TRUE(ctx, pt.is_char_boundary(6));
  EXPECT_TRUE(ctx, !pt.is_char_boundary(7));
  EXPECT_TRUE(ctx, !pt.is_char_boundary(8));
  EXPECT_TRUE(ctx, !pt.is_char_boundary(9));
  EXPECT_TRUE(ctx, pt.is_char_boundary(10));
  EXPECT_TRUE(ctx, pt.is_char_boundary(11));

  EXPECT_EQ(ctx, pt.clamp_to_char_boundary_left(8), size_t{6});
  EXPECT_EQ(ctx, pt.clamp_to_char_boundary_right(8), size_t{10});
  EXPECT_EQ(ctx, pt.next_codepoint_offset(0), size_t{1});
  EXPECT_EQ(ctx, pt.next_codepoint_offset(1), size_t{3});
  EXPECT_EQ(ctx, pt.next_codepoint_offset(3), size_t{6});
  EXPECT_EQ(ctx, pt.next_codepoint_offset(6), size_t{10});
  EXPECT_EQ(ctx, pt.next_codepoint_offset(10), size_t{11});
  EXPECT_EQ(ctx, pt.prev_codepoint_offset(11), size_t{10});
  EXPECT_EQ(ctx, pt.prev_codepoint_offset(10), size_t{6});
  EXPECT_EQ(ctx, pt.prev_codepoint_offset(6), size_t{3});
  EXPECT_EQ(ctx, pt.prev_codepoint_offset(3), size_t{1});
  EXPECT_EQ(ctx, pt.prev_codepoint_offset(1), size_t{0});

  const auto snap1 = pt.snapshot();
  pt.insert(6, "λ");  // 2-byte Greek lambda before rocket
  const auto snap2 = pt.snapshot();
  pt.erase(0, pt.byte_length());

  std::atomic<bool> worker_ok{true};
  {
    std::jthread reader([&]() {
      for (int i = 0; i < 200; ++i) {
        if (snap1.text() != "aé€🚀z" || snap2.text() != "aé€λ🚀z") {
          worker_ok.store(false);
          break;
        }
      }
    });
    for (int i = 0; i < 200; ++i) {
      pt.insert(0, "mutating\n");
    }
  }
  EXPECT_TRUE(ctx, worker_ok.load());
  EXPECT_EQ(ctx, snap1.text(), std::string("aé€🚀z"));
  EXPECT_EQ(ctx, snap2.text(), std::string("aé€λ🚀z"));
}

void testPieceTable100kLinesSyntheticLoadAndEdits(TestContext& ctx) {
  constexpr size_t kLineCount = 100000;
  std::string large;
  large.reserve(kLineCount * 24);
  for (size_t i = 0; i < kLineCount; ++i) {
    large += "rank_metric_line_";
    large += std::to_string(i);
    large += '\n';
  }

  PieceTable pt(large);
  EXPECT_EQ(ctx, pt.line_count(), kLineCount + 1);
  EXPECT_EQ(ctx, pt.line_text(0), std::string("rank_metric_line_0"));
  EXPECT_EQ(ctx, pt.line_text(49999), std::string("rank_metric_line_49999"));
  EXPECT_EQ(ctx, pt.line_text(99999), std::string("rank_metric_line_99999"));
  EXPECT_EQ(ctx, pt.line_text(100000), std::string(""));

  // Perform 250 scattered insertions & deletions across the 100k-line document.
  for (size_t step = 0; step < 250; ++step) {
    const size_t target_line = (step * 397) % kLineCount;
    const LineRange lr = pt.line_range(target_line);
    pt.insert(lr.content_end_byte, "_patched");
  }
  EXPECT_EQ(ctx, pt.line_count(), kLineCount + 1);
  EXPECT_EQ(ctx, pt.line_text(0), std::string("rank_metric_line_0_patched"));
  EXPECT_EQ(ctx, pt.line_text(397), std::string("rank_metric_line_397_patched"));

  const TextPoint pt_mid = pt.offset_to_point(pt.line_range(75000).start_byte + 5);
  EXPECT_EQ(ctx, pt_mid, (TextPoint{75000, 5}));
  EXPECT_EQ(ctx, pt.point_to_offset(pt_mid), pt.line_range(75000).start_byte + 5);
}

void testSelectionSetSortingMergingMovementAndCtrlD(TestContext& ctx) {
  PieceTable pt("foo bar foo\n  x\nfoo baz foofoo");
  SelectionSet sel;

  // Unsorted + duplicate carets + overlapping selections normalize cleanly.
  sel.add_cursor(8);
  sel.add_cursor(0);
  sel.add_cursor(8);  // duplicate of 8
  EXPECT_EQ(ctx, sel.size(), size_t{2});
  EXPECT_EQ(ctx, sel.ranges()[0].active_byte, size_t{0});
  EXPECT_EQ(ctx, sel.ranges()[1].active_byte, size_t{8});
  EXPECT_EQ(ctx, sel.primary().active_byte, size_t{8});

  // Overlapping ranges [0, 5) and [3, 9) merge into [0, 9).
  sel.set_ranges({SelectionRange{3, 9}, SelectionRange{0, 5}}, 0);
  EXPECT_EQ(ctx, sel.size(), size_t{1});
  EXPECT_EQ(ctx, sel.primary().start_byte(), size_t{0});
  EXPECT_EQ(ctx, sel.primary().end_byte(), size_t{9});

  // Sticky preferred_visual_col across shorter blank/indented middle line:
  // Line 0 col 10 -> move_down to line 1 ("  x", len 3 -> col 3) -> move_down to line 2 col 10!
  sel.set_single(SelectionRange::caret(pt.point_to_offset({0, 10})));
  sel.move_down(pt, false);
  EXPECT_EQ(ctx, pt.offset_to_point(sel.primary().active_byte), (TextPoint{1, 3}));
  sel.move_down(pt, false);
  EXPECT_EQ(ctx, pt.offset_to_point(sel.primary().active_byte), (TextPoint{2, 10}));

  // Ctrl+D (`add_next_occurrence`): caret on second "foo" (offset 9) -> selects [8, 11) -> next [16, 19) ->
  // next [24, 27) -> next [27, 30) (touching "foofoo" stays 2 distinct selections!) -> wrap [0, 3) -> exhausted!
  sel.set_single(SelectionRange::caret(9));
  EXPECT_TRUE(ctx, sel.add_next_occurrence(pt));
  EXPECT_EQ(ctx, sel.size(), size_t{1});
  EXPECT_EQ(ctx, sel.primary().start_byte(), size_t{8});
  EXPECT_EQ(ctx, sel.primary().end_byte(), size_t{11});

  EXPECT_TRUE(ctx, sel.add_next_occurrence(pt));
  EXPECT_EQ(ctx, sel.size(), size_t{2});
  EXPECT_TRUE(ctx, sel.add_next_occurrence(pt));
  EXPECT_EQ(ctx, sel.size(), size_t{3});
  EXPECT_TRUE(ctx, sel.add_next_occurrence(pt));
  EXPECT_EQ(ctx, sel.size(), size_t{4});
  EXPECT_TRUE(ctx, sel.add_next_occurrence(pt));  // wraps to [0, 3)
  EXPECT_EQ(ctx, sel.size(), size_t{5});
  EXPECT_TRUE(ctx, !sel.add_next_occurrence(pt));  // all 5 occurrences selected!
}

void testEditHistoryMultiCursorUndoRedoAndCoalescing(TestContext& ctx) {
  BufferEngine eng("val = 1;\nval = 2;\nval = 3;");
  uint64_t observed_rev = 0;
  size_t callback_count = 0;
  std::vector<BufferEditDelta> last_deltas;
  const auto listener_id = eng.add_change_listener([&](const BufferChangeEvent& ev) {
    observed_rev = ev.revision;
    ++callback_count;
    last_deltas.assign(ev.deltas.begin(), ev.deltas.end());
  });

  // Select all three "val" occurrences via Ctrl+D.
  eng.set_cursor(1);
  EXPECT_TRUE(ctx, eng.add_next_occurrence());
  EXPECT_TRUE(ctx, eng.add_next_occurrence());
  EXPECT_TRUE(ctx, eng.add_next_occurrence());
  EXPECT_EQ(ctx, eng.selections().size(), size_t{3});

  // Type 'r', 'a', 'n', 'k' one character at a time: should coalesce into ONE undo transaction!
  eng.insert_text("r");
  eng.insert_text("a");
  eng.insert_text("n");
  eng.insert_text("k");
  EXPECT_EQ(ctx, eng.text(), std::string("rank = 1;\nrank = 2;\nrank = 3;"));
  EXPECT_EQ(ctx, eng.history().undo_depth(), size_t{1});
  EXPECT_EQ(ctx, eng.revision(), uint64_t{4});
  EXPECT_EQ(ctx, observed_rev, uint64_t{4});
  EXPECT_EQ(ctx, callback_count, size_t{4});
  EXPECT_EQ(ctx, last_deltas.size(), size_t{3});

  // Single undo restores all three "val" occurrences AND the 3 selections!
  EXPECT_TRUE(ctx, eng.undo());
  EXPECT_EQ(ctx, eng.text(), std::string("val = 1;\nval = 2;\nval = 3;"));
  EXPECT_EQ(ctx, eng.selections().size(), size_t{3});
  EXPECT_EQ(ctx, eng.slice(eng.selections().ranges()[0].start_byte(),
                           eng.selections().ranges()[0].byte_length()),
            std::string("val"));

  // Single redo re-applies "rank" across all 3 cursors!
  EXPECT_TRUE(ctx, eng.redo());
  EXPECT_EQ(ctx, eng.text(), std::string("rank = 1;\nrank = 2;\nrank = 3;"));
  EXPECT_EQ(ctx, eng.selections().size(), size_t{3});

  // Moving cursors breaks coalescing; backspace + newline_with_autoindent work across cursors.
  eng.clear_secondary_cursors();
  eng.load_text("  if (ready) {}");
  eng.set_cursor(eng.text().find('{') + 1);  // between '{' and '}'
  eng.newline_with_autoindent();
  EXPECT_EQ(ctx, eng.text(), std::string("  if (ready) {\n      \n  }"));
  EXPECT_EQ(ctx, eng.offset_to_point(eng.selections().primary().active_byte), (TextPoint{1, 6}));
  EXPECT_TRUE(ctx, eng.undo());
  EXPECT_EQ(ctx, eng.text(), std::string("  if (ready) {}"));

  EXPECT_TRUE(ctx, eng.remove_change_listener(listener_id));
}

void testAnchorStoreGravityAcrossInsertDeleteUndoRedo(TestContext& ctx) {
  BufferEngine eng("0123456789");
  const AnchorId a_before = eng.create_anchor(2, Gravity::Right);
  const AnchorId a_left = eng.create_anchor(5, Gravity::Left);
  const AnchorId a_right = eng.create_anchor(5, Gravity::Right);
  const AnchorId a_after = eng.create_anchor(8, Gravity::Left);

  // Insert "XYZ" (3 bytes) at exact offset 5:
  // a_before (2) -> 2; a_left (5, Left) -> 5; a_right (5, Right) -> 8; a_after (8) -> 11.
  eng.set_cursor(5);
  eng.insert_text("XYZ");
  EXPECT_EQ(ctx, eng.text(), std::string("01234XYZ56789"));
  EXPECT_EQ(ctx, eng.anchor_offset(a_before).value_or(999), size_t{2});
  EXPECT_EQ(ctx, eng.anchor_offset(a_left).value_or(999), size_t{5});
  EXPECT_EQ(ctx, eng.anchor_offset(a_right).value_or(999), size_t{8});
  EXPECT_EQ(ctx, eng.anchor_offset(a_after).value_or(999), size_t{11});

  // Delete [3, 10) ("34XYZ56", 7 bytes) covering a_left (5) and a_right (8):
  // a_before (2) -> 2; interior anchors clamp to 3; a_after (11) -> 11 - 7 = 4.
  eng.replace_range(3, 7, "");
  EXPECT_EQ(ctx, eng.text(), std::string("012789"));
  EXPECT_EQ(ctx, eng.anchor_offset(a_before).value_or(999), size_t{2});
  EXPECT_EQ(ctx, eng.anchor_offset(a_left).value_or(999), size_t{3});
  EXPECT_EQ(ctx, eng.anchor_offset(a_right).value_or(999), size_t{3});
  EXPECT_EQ(ctx, eng.anchor_offset(a_after).value_or(999), size_t{4});

  // Undo deletion -> restores interior anchors a_left (5), a_right (8), and a_after (11)!
  EXPECT_TRUE(ctx, eng.undo());
  EXPECT_EQ(ctx, eng.text(), std::string("01234XYZ56789"));
  EXPECT_EQ(ctx, eng.anchor_offset(a_left).value_or(999), size_t{5});
  EXPECT_EQ(ctx, eng.anchor_offset(a_right).value_or(999), size_t{8});
  EXPECT_EQ(ctx, eng.anchor_offset(a_after).value_or(999), size_t{11});

  // Undo insertion -> restores all anchors to original positions (2, 5, 5, 8)!
  EXPECT_TRUE(ctx, eng.undo());
  EXPECT_EQ(ctx, eng.text(), std::string("0123456789"));
  EXPECT_EQ(ctx, eng.anchor_offset(a_before).value_or(999), size_t{2});
  EXPECT_EQ(ctx, eng.anchor_offset(a_left).value_or(999), size_t{5});
  EXPECT_EQ(ctx, eng.anchor_offset(a_right).value_or(999), size_t{5});
  EXPECT_EQ(ctx, eng.anchor_offset(a_after).value_or(999), size_t{8});

  // Redo insertion -> Gravity::Left stays 5, Gravity::Right shifts to 8 again!
  EXPECT_TRUE(ctx, eng.redo());
  EXPECT_EQ(ctx, eng.anchor_offset(a_left).value_or(999), size_t{5});
  EXPECT_EQ(ctx, eng.anchor_offset(a_right).value_or(999), size_t{8});
}

void testBufferEngineWordMotionBackspaceDeleteAndDeltas(TestContext& ctx) {
  BufferEngine eng("mpi_send(buf, count);\r\n🚀end");
  eng.set_cursor(0);
  eng.move_word_right(false);
  EXPECT_EQ(ctx, eng.selections().primary().active_byte, size_t{8});  // after "mpi_send"
  eng.move_word_right(false);
  EXPECT_EQ(ctx, eng.selections().primary().active_byte, size_t{9});  // after "("
  eng.move_word_right(true);                                          // extend selection over "buf"
  EXPECT_EQ(ctx, eng.slice(eng.selections().primary().start_byte(),
                           eng.selections().primary().byte_length()),
            std::string("buf"));
  eng.move_word_left(false);
  EXPECT_EQ(ctx, eng.selections().primary().active_byte, size_t{9});
  eng.move_line_end(false);
  EXPECT_EQ(ctx, eng.selections().primary().active_byte, size_t{21});  // before "\r\n"

  // delete_forward across CRLF deletes "\r\n" atomically; next delete_forward deletes 4-byte "🚀"!
  BufferEditDelta captured{};
  (void)eng.add_change_listener([&](const BufferChangeEvent& ev) {
    if (!ev.deltas.empty()) captured = ev.deltas.front();
  });
  eng.delete_forward();
  EXPECT_EQ(ctx, eng.line_count(), size_t{1});
  EXPECT_EQ(ctx, captured.start_point, (TextPoint{0, 21}));
  EXPECT_EQ(ctx, captured.old_end_point, (TextPoint{1, 0}));
  EXPECT_EQ(ctx, captured.new_end_point, (TextPoint{0, 21}));

  eng.delete_forward();  // deletes 4-byte rocket
  EXPECT_EQ(ctx, eng.text(), std::string("mpi_send(buf, count);end"));
  EXPECT_TRUE(ctx, eng.undo());
  EXPECT_EQ(ctx, eng.text(), std::string("mpi_send(buf, count);🚀end"));

  // Backspace behind 4-byte rocket removes entire 4-byte UTF-8 sequence cleanly.
  eng.set_cursor(eng.text().rfind("end"));
  eng.backspace();
  EXPECT_EQ(ctx, eng.text(), std::string("mpi_send(buf, count);end"));

  // Coalesced single-char typing with Left/Right anchors at insertion point restores on single undo.
  const size_t pos = eng.text().rfind("end");
  const AnchorId left_id = eng.create_anchor(pos, Gravity::Left);
  const AnchorId right_id = eng.create_anchor(pos, Gravity::Right);
  eng.set_cursor(pos);
  eng.insert_text("_");
  eng.insert_text("o");
  eng.insert_text("k");
  EXPECT_EQ(ctx, eng.text(), std::string("mpi_send(buf, count);_okend"));
  EXPECT_EQ(ctx, eng.anchor_offset(left_id).value_or(999), pos);
  EXPECT_EQ(ctx, eng.anchor_offset(right_id).value_or(999), pos + 3);
  EXPECT_TRUE(ctx, eng.undo());
  EXPECT_EQ(ctx, eng.text(), std::string("mpi_send(buf, count);end"));
  EXPECT_EQ(ctx, eng.anchor_offset(left_id).value_or(999), pos);
  EXPECT_EQ(ctx, eng.anchor_offset(right_id).value_or(999), pos);

  eng.begin_undo_group();
  eng.insert_text("A");
  eng.move_line_start(false);
  eng.insert_text("// ");
  eng.end_undo_group();
  EXPECT_EQ(ctx, eng.text(), std::string("// mpi_send(buf, count);Aend"));
  EXPECT_TRUE(ctx, eng.undo());
  EXPECT_EQ(ctx, eng.text(), std::string("mpi_send(buf, count);end"));
}

void testUnifiedFiveCategoryAnchorsShiftAndUndo(TestContext& ctx) {
  std::string src;
  for (int i = 0; i < 12; ++i) {
    src += "int line_" + std::to_string(i) + " = " + std::to_string(i) + ";\n";
  }
  BufferEngine eng(src);

  const AnchorId bpId = eng.create_anchor(eng.line_range(4).start_byte, Gravity::Right, AnchorCategory::Breakpoint, 1);
  const AnchorId pcId = eng.create_anchor(eng.line_range(5).start_byte, Gravity::Right, AnchorCategory::RankPC, 0);
  const AnchorId dgId = eng.create_anchor(eng.line_range(6).start_byte, Gravity::Right, AnchorCategory::Diagnostic, 7);
  const AnchorId gdId = eng.create_anchor(eng.line_range(7).start_byte, Gravity::Right, AnchorCategory::GitDiff, 2);
  const AnchorId exId = eng.create_anchor(eng.line_range(8).start_byte, Gravity::Right, AnchorCategory::Extmark, 99);

  EXPECT_EQ(ctx, eng.anchors().by_category(AnchorCategory::Breakpoint).size(), size_t{1});
  EXPECT_EQ(ctx, eng.anchors().by_category(AnchorCategory::RankPC).size(), size_t{1});
  EXPECT_EQ(ctx, eng.anchors().by_category(AnchorCategory::Diagnostic).size(), size_t{1});
  EXPECT_EQ(ctx, eng.anchors().by_category(AnchorCategory::GitDiff).size(), size_t{1});
  EXPECT_EQ(ctx, eng.anchors().by_category(AnchorCategory::Extmark).size(), size_t{1});

  auto lineOf = [&](AnchorId id) -> size_t {
    return eng.offset_to_point(eng.anchor_offset(id).value()).line;
  };

  // Insert 3 lines above line 4 -> all 5 categories shift by +3 synchronously.
  eng.set_cursor(eng.line_range(1).start_byte);
  eng.insert_text("// ins A\n// ins B\n// ins C\n");
  EXPECT_EQ(ctx, lineOf(bpId), size_t{7});
  EXPECT_EQ(ctx, lineOf(pcId), size_t{8});
  EXPECT_EQ(ctx, lineOf(dgId), size_t{9});
  EXPECT_EQ(ctx, lineOf(gdId), size_t{10});
  EXPECT_EQ(ctx, lineOf(exId), size_t{11});

  // Delete 1 line above -> all 5 categories shift by -1 synchronously.
  const size_t delStart = eng.line_range(0).start_byte;
  const size_t delEnd = eng.line_range(1).start_byte;
  eng.replace_range(delStart, delEnd - delStart, "");
  EXPECT_EQ(ctx, lineOf(bpId), size_t{6});
  EXPECT_EQ(ctx, lineOf(pcId), size_t{7});
  EXPECT_EQ(ctx, lineOf(dgId), size_t{8});
  EXPECT_EQ(ctx, lineOf(gdId), size_t{9});
  EXPECT_EQ(ctx, lineOf(exId), size_t{10});

  // Undo delete + undo insert -> every marker restores to its exact original 0-based line!
  EXPECT_TRUE(ctx, eng.undo());
  EXPECT_TRUE(ctx, eng.undo());
  EXPECT_EQ(ctx, lineOf(bpId), size_t{4});
  EXPECT_EQ(ctx, lineOf(pcId), size_t{5});
  EXPECT_EQ(ctx, lineOf(dgId), size_t{6});
  EXPECT_EQ(ctx, lineOf(gdId), size_t{7});
  EXPECT_EQ(ctx, lineOf(exId), size_t{8});

  // clear_category removes only the targeted category.
  eng.anchors().clear_category(AnchorCategory::GitDiff);
  EXPECT_EQ(ctx, eng.anchors().by_category(AnchorCategory::GitDiff).size(), size_t{0});
  EXPECT_EQ(ctx, eng.anchors().by_category(AnchorCategory::Breakpoint).size(), size_t{1});
}

void testAutocompleteInsertionSingleAtomicUndoStep(TestContext& ctx) {
  BufferEngine eng("int main() {\n  std::\n  return 0;\n}\n");
  // Place a breakpoint anchor on `  return 0;` (0-based line 2).
  const AnchorId bpId =
      eng.create_anchor(eng.line_range(2).start_byte, Gravity::Right, AnchorCategory::Breakpoint);

  // Simulate user typing "vec" character-by-character after `std::` (coalesced into undo step 1).
  const size_t afterScope = eng.text().find("std::") + 5;
  eng.set_cursor(afterScope);
  eng.insert_text("v");
  eng.insert_text("e");
  eng.insert_text("c");
  EXPECT_EQ(ctx, eng.text(), std::string("int main() {\n  std::vec\n  return 0;\n}\n"));
  EXPECT_EQ(ctx, eng.history().undo_depth(), size_t{1});

  // Accept completion `vector<int>` replacing prefix `"vec"` + inserting `#include <vector>\n`
  // via ScopedUndoGroup: must break prior typing coalesce and group into ONE atomic undo step!
  {
    BufferEngine::ScopedUndoGroup undoGroup(eng, /*breakPriorCoalesce=*/true);
    const size_t activeByte = eng.selections().primary().active_byte;
    const size_t prefixStart = activeByte - 3;  // "vec"
    eng.replace_range(prefixStart, 3, "vector<int>");
    eng.replace_range(0, 0, "#include <vector>\n");
    eng.set_cursor(prefixStart + std::string("#include <vector>\n").size() +
                   std::string("vector<int>").size());
  }

  const std::string acceptedText =
      "#include <vector>\nint main() {\n  std::vector<int>\n  return 0;\n}\n";
  EXPECT_EQ(ctx, eng.text(), acceptedText);
  EXPECT_EQ(ctx, eng.history().undo_depth(), size_t{2});
  EXPECT_EQ(ctx, eng.offset_to_point(*eng.anchor_offset(bpId)).line, size_t{3});

  // ONE undo() reverts the entire completion (both `vector<int>` -> `vec` and `#include <vector>\n`)
  // and leaves pre-completion typing `"vec"` intact as its own undo step!
  EXPECT_TRUE(ctx, eng.undo());
  EXPECT_EQ(ctx, eng.text(), std::string("int main() {\n  std::vec\n  return 0;\n}\n"));
  EXPECT_EQ(ctx, eng.offset_to_point(*eng.anchor_offset(bpId)).line, size_t{2});
  EXPECT_EQ(ctx, eng.history().undo_depth(), size_t{1});

  // ONE redo() re-applies the entire completion atomically!
  EXPECT_TRUE(ctx, eng.redo());
  EXPECT_EQ(ctx, eng.text(), acceptedText);
  EXPECT_EQ(ctx, eng.offset_to_point(*eng.anchor_offset(bpId)).line, size_t{3});
}

}  // namespace

int main() {
  TestContext ctx;
  struct NamedCase {
    const char* name;
    void (*fn)(TestContext&);
  };
  const NamedCase cases[] = {
      {"testPieceTableSplitsLinesAndCrlf", &testPieceTableSplitsLinesAndCrlf},
      {"testPieceTableUtf8BoundariesAndSnapshotConcurrency", &testPieceTableUtf8BoundariesAndSnapshotConcurrency},
      {"testPieceTable100kLinesSyntheticLoadAndEdits", &testPieceTable100kLinesSyntheticLoadAndEdits},
      {"testSelectionSetSortingMergingMovementAndCtrlD", &testSelectionSetSortingMergingMovementAndCtrlD},
      {"testEditHistoryMultiCursorUndoRedoAndCoalescing", &testEditHistoryMultiCursorUndoRedoAndCoalescing},
      {"testAnchorStoreGravityAcrossInsertDeleteUndoRedo", &testAnchorStoreGravityAcrossInsertDeleteUndoRedo},
      {"testBufferEngineWordMotionBackspaceDeleteAndDeltas", &testBufferEngineWordMotionBackspaceDeleteAndDeltas},
      {"testUnifiedFiveCategoryAnchorsShiftAndUndo", &testUnifiedFiveCategoryAnchorsShiftAndUndo},
      {"testAutocompleteInsertionSingleAtomicUndoStep", &testAutocompleteInsertionSingleAtomicUndoStep},
  };

  for (const auto& tc : cases) {
    ctx.current_test = tc.name;
    const int before = ctx.failures;
    tc.fn(ctx);
    if (ctx.failures == before) {
      std::printf("[PASS] %s\n", tc.name);
    }
  }

  if (ctx.failures != 0) {
    std::fprintf(stderr, "test_editor_core: %d test(s) FAILED\n", ctx.failures);
    return EXIT_FAILURE;
  }
  std::printf("test_editor_core: all %zu test suites PASSED\n", std::size(cases));
  return EXIT_SUCCESS;
}
