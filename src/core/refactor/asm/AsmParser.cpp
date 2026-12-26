/**
 * @file AsmParser.cpp
 * @brief Structured Assembly parser populating Prompt 657 `ast::AstArena` and typed IR
 *        (sections, labels, directives, macros, data definitions, structured operands, routines).
 */

#include "AsmParser.hpp"
#include "AsmParserInternal.hpp"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace gridlock::core::refactor::asm_engine {

using detail::asciiLower;
using detail::isDataKeyword;
using detail::isSectionCodeByName;
using detail::parseSingleOperand;
using detail::splitAttMnemonicSuffix;
using detail::trimSv;

std::optional<std::size_t> AsmProgram::routineAtLine(std::uint32_t line) const noexcept {
  for (std::size_t i = 0; i < routines.size(); ++i) {
    if (line >= routines[i].startLine && line <= routines[i].endLine) return i;
  }
  return std::nullopt;
}

bool AsmProgram::hasOpaqueInLines(std::uint32_t startLine, std::uint32_t endLine) const noexcept {
  for (const AsmLineRecord& ln : stream.lines) {
    if (ln.lineIndex < startLine || ln.lineIndex > endLine) continue;
    if (ln.isOpaque) return true;
  }
  return false;
}

AsmProgram parseAsm(std::string_view source, AsmDialect dialect, bool isPreprocessed) {
  AsmProgram prog;
  prog.arena = ast::AstArena(std::string(source));
  prog.stream = lexAssembly(source, dialect, isPreprocessed);
  prog.dialect = dialect;
  prog.isPreprocessed = isPreprocessed;

  const ast::NodeId rootId = prog.arena.addNode(
      ast::AstNodeKind::Module,
      ast::SyntaxSpan{0, static_cast<std::uint64_t>(source.size()), 0, 0});

  // Default implicit `.text` section until an explicit section directive appears.
  AsmSection defaultSec;
  defaultSec.name = ".text";
  defaultSec.isCode = true;
  defaultSec.startLine = 0;
  defaultSec.endLine = prog.stream.lines.empty() ? 0 : prog.stream.lines.back().lineIndex;
  defaultSec.nodeId = prog.arena.addNode(ast::AstNodeKind::ImplOrBlock,
                                         ast::SyntaxSpan{0, 0, 0, 0}, rootId);
  prog.sections.push_back(defaultSec);

  const bool isNasm = (dialect == AsmDialect::X86NasmMasm);
  std::size_t curSecIdx = 0;
  std::string curParentLabel;
  std::vector<std::size_t> macroStack;
  std::unordered_set<std::string> globalSymbols;
  std::unordered_set<std::string> funcTypeSymbols;
  std::unordered_map<std::string, std::uint32_t> sizeEndLine;

  const auto& toks = prog.stream.tokens;

  auto curParentNode = [&]() -> ast::NodeId {
    if (!macroStack.empty()) return prog.macros[macroStack.back()].nodeId;
    return prog.sections[curSecIdx].nodeId;
  };

  auto curMacroIdx = [&]() -> std::int32_t {
    return macroStack.empty() ? -1 : static_cast<std::int32_t>(macroStack.back());
  };

  auto addOcc = [&](AsmSymbolRole role, std::string name, ast::SyntaxSpan sp, std::uint32_t lineIdx,
                    bool isQualNasm = false, int numId = -1, bool numFwd = true, bool opq = false) {
    AsmSymbolOccurrence occ;
    occ.role = role;
    occ.name = std::move(name);
    occ.parentLabelName = curParentLabel;
    occ.span = sp;
    occ.lineIndex = lineIdx;
    occ.sectionIndex = curSecIdx;
    occ.macroIndex = curMacroIdx();
    occ.numericId = numId;
    occ.numericForward = numFwd;
    occ.isQualifiedNasmLocal = isQualNasm;
    occ.isOpaque = opq;
    prog.occurrences.push_back(std::move(occ));
  };

  // Process each line, splitting GAS `;` statement separators into sub-statements.
  for (const AsmLineRecord& line : prog.stream.lines) {
    if (line.tokenBegin >= line.tokenEnd) continue;

    // Preprocessor line (`#if`, `#define`, etc.).
    if (line.isPreprocessor && toks[line.tokenBegin].kind == AsmTokenKind::PreprocessorLine) {
      AsmDirective dir;
      dir.kind = AsmDirectiveKind::Preprocessor;
      dir.keyword = std::string(toks[line.tokenBegin].text(source));
      dir.lineIndex = line.lineIndex;
      dir.sectionIndex = curSecIdx;
      dir.span = toks[line.tokenBegin].span;
      dir.isOpaque = true;
      dir.stmtIndex = prog.statements.size();
      dir.nodeId = prog.arena.addNode(ast::AstNodeKind::Unknown, dir.span, curParentNode());
      prog.directives.push_back(std::move(dir));
      prog.statements.push_back(AsmStatement{AsmStatementKind::Preprocessor,
                                             prog.directives.size() - 1, line.lineIndex,
                                             curSecIdx, toks[line.tokenBegin].span, true,
                                             curMacroIdx()});
      continue;
    }

    // Split line tokens into semicolon-separated sub-statements (GAS only; NASM `;` is comment).
    std::vector<std::pair<std::size_t, std::size_t>> subStmts;
    std::size_t subStart = line.tokenBegin;
    for (std::size_t ti = line.tokenBegin; ti < line.tokenEnd; ++ti) {
      if (!isNasm && toks[ti].kind == AsmTokenKind::Semicolon) {
        if (ti > subStart) subStmts.push_back({subStart, ti});
        subStart = ti + 1;
      }
    }
    if (subStart < line.tokenEnd) subStmts.push_back({subStart, line.tokenEnd});

    for (auto [sBegin, sEnd] : subStmts) {
      if (sBegin >= sEnd) continue;

      // Track opaque paste inside active macro.
      bool stmtOpaque = line.isOpaque;
      for (std::size_t ti = sBegin; ti < sEnd; ++ti) {
        if (toks[ti].isOpaque) {
          stmtOpaque = true;
          if (!macroStack.empty()) prog.macros[macroStack.back()].hasDynamicPaste = true;
        }
      }

      // 1. Check leading label(s) ending in `:` (e.g., `foo:`, `.loop:`, `%%skip:`, `1:`).
      std::string inlineDataLabel;
      while (sBegin + 1 < sEnd && toks[sBegin + 1].kind == AsmTokenKind::Colon &&
             (toks[sBegin].kind == AsmTokenKind::Identifier ||
              toks[sBegin].kind == AsmTokenKind::LocalLabel ||
              toks[sBegin].kind == AsmTokenKind::MacroLocal ||
              toks[sBegin].kind == AsmTokenKind::Number)) {
        const AsmToken& lt = toks[sBegin];
        AsmLabelDef lbl;
        lbl.name = std::string(lt.text(source));
        lbl.nameSpan = lt.span;
        lbl.span = ast::SyntaxSpan{lt.span.start, toks[sBegin + 1].span.end, lt.span.line, lt.span.col};
        lbl.lineIndex = line.lineIndex;
        lbl.sectionIndex = curSecIdx;
        lbl.macroIndex = curMacroIdx();
        lbl.isOpaque = stmtOpaque;
        lbl.stmtIndex = prog.statements.size();

        if (lt.kind == AsmTokenKind::Number && !isNasm) {
          lbl.kind = AsmLabelKind::GasNumeric;
          if (const auto nv = parseAsmIntLiteral(lbl.name); nv && *nv >= 0 && *nv <= 9) {
            lbl.numericId = static_cast<int>(*nv);
          }
          lbl.fullQualifiedName = lbl.name;
        } else if (lt.kind == AsmTokenKind::MacroLocal) {
          lbl.kind = AsmLabelKind::NasmMacroLocal;
          lbl.fullQualifiedName = lbl.name;
        } else if (lt.kind == AsmTokenKind::LocalLabel && isNasm) {
          lbl.kind = AsmLabelKind::NasmLocal;
          lbl.parentLabelName = curParentLabel;
          lbl.fullQualifiedName = curParentLabel.empty() ? lbl.name : (curParentLabel + lbl.name);
        } else if (lt.kind == AsmTokenKind::LocalLabel) {
          lbl.kind = AsmLabelKind::GasDotL;
          lbl.fullQualifiedName = lbl.name;
        } else {
          lbl.kind = AsmLabelKind::Global;
          lbl.fullQualifiedName = lbl.name;
          if (macroStack.empty()) curParentLabel = lbl.name;
        }
        lbl.nodeId = prog.arena.addNode(ast::AstNodeKind::FnDecl, lbl.span, curParentNode());
        if (prog.arena.isValid(lbl.nodeId)) prog.arena.nodeMut(lbl.nodeId).nameSpan = lbl.nameSpan;

        const AsmSymbolRole occRole =
            (lbl.kind == AsmLabelKind::NasmMacroLocal) ? AsmSymbolRole::MacroLocal : AsmSymbolRole::LabelDef;
        addOcc(occRole, lbl.name, lbl.nameSpan, line.lineIndex, false, lbl.numericId, true, stmtOpaque);
        inlineDataLabel = lbl.name;
        prog.labels.push_back(std::move(lbl));
        prog.statements.push_back(AsmStatement{AsmStatementKind::Label, prog.labels.size() - 1,
                                               line.lineIndex, curSecIdx, prog.labels.back().span,
                                               stmtOpaque, curMacroIdx()});
        sBegin += 2;
      }

      if (sBegin >= sEnd) continue;

      const ast::SyntaxSpan stmtSpan{toks[sBegin].span.start, toks[sEnd - 1].span.end,
                                     toks[sBegin].span.line, toks[sBegin].span.col};
      const std::string firstLow = asciiLower(toks[sBegin].text(source));

      // 2. NASM label-less-colon equate `NAME equ VAL` or data `msg db "a;b", 0`.
      if (isNasm && sBegin + 1 < sEnd && toks[sBegin].kind == AsmTokenKind::Identifier) {
        const std::string secondLow = asciiLower(toks[sBegin + 1].text(source));
        if (secondLow == "equ") {
          AsmDirective dir;
          dir.kind = AsmDirectiveKind::Equ;
          dir.keyword = "equ";
          dir.symbolName = std::string(toks[sBegin].text(source));
          dir.symbolSpan = toks[sBegin].span;
          if (sBegin + 2 < sEnd) {
            dir.valueSpan = ast::SyntaxSpan{toks[sBegin + 2].span.start, toks[sEnd - 1].span.end,
                                            toks[sBegin + 2].span.line, toks[sBegin + 2].span.col};
            dir.valueText = std::string(trimSv(dir.valueSpan.slice(source)));
          }
          dir.lineIndex = line.lineIndex;
          dir.sectionIndex = curSecIdx;
          dir.span = stmtSpan;
          dir.isOpaque = stmtOpaque;
          dir.stmtIndex = prog.statements.size();
          dir.nodeId = prog.arena.addNode(ast::AstNodeKind::ConstDecl, stmtSpan, curParentNode());
          addOcc(AsmSymbolRole::EquateDef, dir.symbolName, dir.symbolSpan, line.lineIndex, false, -1, true, stmtOpaque);
          prog.directives.push_back(std::move(dir));
          prog.statements.push_back(AsmStatement{AsmStatementKind::Directive, prog.directives.size() - 1,
                                                 line.lineIndex, curSecIdx, stmtSpan, stmtOpaque, curMacroIdx()});
          continue;
        }
        std::uint32_t w = 0;
        bool isStr = false;
        bool isRes = false;
        if (isDataKeyword(secondLow, true, w, isStr, isRes)) {
          inlineDataLabel = std::string(toks[sBegin].text(source));
          addOcc(AsmSymbolRole::LabelDef, inlineDataLabel, toks[sBegin].span, line.lineIndex, false, -1, true, stmtOpaque);
          ++sBegin;
        }
      }

      const std::string kwLow = asciiLower(toks[sBegin].text(source));

      // 3. Macro begin / end (`%macro`/`%endmacro`, `.macro`/`.endm`).
      if (kwLow == "%macro" || kwLow == "%imacro" || kwLow == ".macro") {
        AsmMacroDef m;
        m.isNasm = (kwLow[0] == '%');
        m.startLine = line.lineIndex;
        m.endLine = line.lineIndex;
        m.headerSpan = stmtSpan;
        m.fullSpan = stmtSpan;
        m.isClosed = false;
        if (sBegin + 1 < sEnd) {
          m.name = std::string(toks[sBegin + 1].text(source));
          m.nameSpan = toks[sBegin + 1].span;
        }
        if (m.isNasm && sBegin + 2 < sEnd) {
          if (const auto cnt = parseAsmIntLiteral(toks[sBegin + 2].text(source))) {
            m.nasmParamCount = static_cast<int>(*cnt);
          }
        } else if (!m.isNasm) {
          for (std::size_t pi = sBegin + 2; pi < sEnd; ++pi) {
            if (toks[pi].kind == AsmTokenKind::Identifier) {
              m.paramNames.push_back(std::string(toks[pi].text(source)));
            }
          }
        }
        m.nodeId = prog.arena.addNode(ast::AstNodeKind::ImplOrBlock, stmtSpan, curParentNode());
        prog.macros.push_back(std::move(m));
        macroStack.push_back(prog.macros.size() - 1);
        AsmDirective dir;
        dir.kind = AsmDirectiveKind::MacroBegin;
        dir.keyword = kwLow;
        dir.symbolName = prog.macros.back().name;
        dir.lineIndex = line.lineIndex;
        dir.sectionIndex = curSecIdx;
        dir.span = stmtSpan;
        dir.stmtIndex = prog.statements.size();
        prog.directives.push_back(std::move(dir));
        prog.statements.push_back(AsmStatement{AsmStatementKind::Directive, prog.directives.size() - 1,
                                               line.lineIndex, curSecIdx, stmtSpan, stmtOpaque, curMacroIdx()});
        continue;
      }
      if (kwLow == "%endmacro" || kwLow == ".endm") {
        if (!macroStack.empty()) {
          AsmMacroDef& m = prog.macros[macroStack.back()];
          m.endLine = line.lineIndex;
          m.isClosed = true;
          m.fullSpan.end = stmtSpan.end;
          m.bodySpan = ast::SyntaxSpan{m.headerSpan.end, stmtSpan.start, m.startLine, 0};
          macroStack.pop_back();
        }
        AsmDirective dir;
        dir.kind = AsmDirectiveKind::MacroEnd;
        dir.keyword = kwLow;
        dir.lineIndex = line.lineIndex;
        dir.sectionIndex = curSecIdx;
        dir.span = stmtSpan;
        dir.stmtIndex = prog.statements.size();
        prog.directives.push_back(std::move(dir));
        prog.statements.push_back(AsmStatement{AsmStatementKind::Directive, prog.directives.size() - 1,
                                               line.lineIndex, curSecIdx, stmtSpan, stmtOpaque, curMacroIdx()});
        continue;
      }
      if (!macroStack.empty() &&
          (kwLow == "%if" || kwLow == "%ifdef" || kwLow == "%ifndef" || kwLow == "%rep" ||
           kwLow == ".if" || kwLow == ".ifdef" || kwLow == ".irp" || kwLow == ".irpc" || kwLow == ".rept")) {
        prog.macros[macroStack.back()].hasControlFlow = true;
      }

      // 4. Data definitions (`db`/`dw`/`dd`/`dq`/`.byte`/`.asciz`/...).
      std::uint32_t dataW = 0;
      bool dataStr = false;
      bool dataRes = false;
      if (isDataKeyword(kwLow, isNasm, dataW, dataStr, dataRes)) {
        AsmDataDef d;
        d.labelName = inlineDataLabel;
        d.directive = std::string(toks[sBegin].text(source));
        d.directiveSpan = toks[sBegin].span;
        d.widthBytes = dataW;
        d.isString = dataStr;
        d.isSpaceReserve = dataRes;
        d.sectionIndex = curSecIdx;
        d.lineIndex = line.lineIndex;
        d.stmtIndex = prog.statements.size();
        d.span = stmtSpan;
        std::size_t itemStart = sBegin + 1;
        auto flushItem = [&](std::size_t a, std::size_t b) {
          if (a >= b) return;
          AsmDataItem it;
          it.span = ast::SyntaxSpan{toks[a].span.start, toks[b - 1].span.end, toks[a].span.line, toks[a].span.col};
          it.text = std::string(trimSv(it.span.slice(source)));
          if (toks[a].kind == AsmTokenKind::String) {
            it.isString = true;
            d.isString = true;
          } else {
            it.intValue = parseAsmIntLiteral(it.text);
          }
          for (std::size_t k = a; k < b; ++k) {
            if (toks[k].kind == AsmTokenKind::Identifier || toks[k].kind == AsmTokenKind::LocalLabel) {
              addOcc(AsmSymbolRole::DataExprSym, std::string(toks[k].text(source)), toks[k].span,
                     line.lineIndex, false, -1, true, stmtOpaque);
            }
          }
          d.items.push_back(std::move(it));
        };
        for (std::size_t ti = sBegin + 1; ti < sEnd; ++ti) {
          if (toks[ti].kind == AsmTokenKind::Comma) {
            flushItem(itemStart, ti);
            itemStart = ti + 1;
          }
        }
        flushItem(itemStart, sEnd);
        d.nodeId = prog.arena.addNode(ast::AstNodeKind::VarDecl, stmtSpan, curParentNode());
        prog.dataDefs.push_back(std::move(d));
        prog.statements.push_back(AsmStatement{AsmStatementKind::Data, prog.dataDefs.size() - 1,
                                               line.lineIndex, curSecIdx, stmtSpan, stmtOpaque, curMacroIdx()});
        continue;
      }

      // 5. Directives (section, global, extern, type, size, align, equ, set, define, assign, include, syntax).
      const bool isDirToken =
          toks[sBegin].kind == AsmTokenKind::Directive ||
          (isNasm && (kwLow == "section" || kwLow == "segment" || kwLow == "global" ||
                      kwLow == "extern" || kwLow == "align" || kwLow == "bits" ||
                      kwLow == "default" || kwLow == "cpu"));
      if (isDirToken) {
        AsmDirective dir;
        dir.keyword = std::string(toks[sBegin].text(source));
        dir.lineIndex = line.lineIndex;
        dir.sectionIndex = curSecIdx;
        dir.span = stmtSpan;
        dir.isOpaque = stmtOpaque;
        dir.stmtIndex = prog.statements.size();

        if (kwLow == ".text" || kwLow == ".data" || kwLow == ".rodata" || kwLow == ".bss" ||
            kwLow == ".section" || kwLow == "section" || kwLow == "segment") {
          dir.kind = AsmDirectiveKind::Section;
          std::string secName = (kwLow == ".section" || kwLow == "section" || kwLow == "segment")
                                    ? ((sBegin + 1 < sEnd) ? std::string(toks[sBegin + 1].text(source)) : ".text")
                                    : kwLow;
          prog.sections[curSecIdx].endLine = (line.lineIndex > 0) ? (line.lineIndex - 1) : 0;
          AsmSection sec;
          sec.name = secName;
          sec.isCode = isSectionCodeByName(secName);
          sec.isReadOnlyData = (asciiLower(secName).find("rodata") != std::string::npos);
          sec.startLine = line.lineIndex;
          sec.endLine = prog.stream.lines.back().lineIndex;
          sec.span = stmtSpan;
          sec.nodeId = prog.arena.addNode(ast::AstNodeKind::ImplOrBlock, stmtSpan, rootId);
          prog.sections.push_back(std::move(sec));
          curSecIdx = prog.sections.size() - 1;
          dir.symbolName = secName;
        } else if (kwLow == "global" || kwLow == ".global" || kwLow == ".globl") {
          dir.kind = AsmDirectiveKind::Global;
          if (sBegin + 1 < sEnd) {
            dir.symbolName = std::string(toks[sBegin + 1].text(source));
            dir.symbolSpan = toks[sBegin + 1].span;
            globalSymbols.insert(dir.symbolName);
            addOcc(AsmSymbolRole::DirectiveSym, dir.symbolName, dir.symbolSpan, line.lineIndex, false, -1, true, stmtOpaque);
          }
        } else if (kwLow == "extern" || kwLow == ".extern") {
          dir.kind = AsmDirectiveKind::Extern;
          if (sBegin + 1 < sEnd) {
            dir.symbolName = std::string(toks[sBegin + 1].text(source));
            dir.symbolSpan = toks[sBegin + 1].span;
            addOcc(AsmSymbolRole::DirectiveSym, dir.symbolName, dir.symbolSpan, line.lineIndex, false, -1, true, stmtOpaque);
          }
        } else if (kwLow == ".type") {
          dir.kind = AsmDirectiveKind::Type;
          if (sBegin + 1 < sEnd) {
            dir.symbolName = std::string(toks[sBegin + 1].text(source));
            dir.symbolSpan = toks[sBegin + 1].span;
            addOcc(AsmSymbolRole::DirectiveSym, dir.symbolName, dir.symbolSpan, line.lineIndex, false, -1, true, stmtOpaque);
            const std::string rest = asciiLower(stmtSpan.slice(source));
            if (rest.find("function") != std::string::npos) funcTypeSymbols.insert(dir.symbolName);
          }
        } else if (kwLow == ".size") {
          dir.kind = AsmDirectiveKind::Size;
          if (sBegin + 1 < sEnd) {
            dir.symbolName = std::string(toks[sBegin + 1].text(source));
            dir.symbolSpan = toks[sBegin + 1].span;
            sizeEndLine[dir.symbolName] = line.lineIndex;
            for (std::size_t ti = sBegin + 1; ti < sEnd; ++ti) {
              if (toks[ti].kind == AsmTokenKind::Identifier || toks[ti].kind == AsmTokenKind::LocalLabel) {
                addOcc(AsmSymbolRole::DirectiveSym, std::string(toks[ti].text(source)), toks[ti].span,
                       line.lineIndex, false, -1, true, stmtOpaque);
              }
            }
          }
        } else if (kwLow == ".equ" || kwLow == ".set" || kwLow == "%define" || kwLow == "%assign") {
          dir.kind = (kwLow == ".equ") ? AsmDirectiveKind::Equ
                     : (kwLow == ".set") ? AsmDirectiveKind::Set
                     : (kwLow == "%define") ? AsmDirectiveKind::Define
                     : AsmDirectiveKind::Assign;
          dir.isMutableEquate = (kwLow == ".set" || kwLow == "%assign");
          if (sBegin + 1 < sEnd) {
            dir.symbolName = std::string(toks[sBegin + 1].text(source));
            dir.symbolSpan = toks[sBegin + 1].span;
            addOcc(AsmSymbolRole::EquateDef, dir.symbolName, dir.symbolSpan, line.lineIndex, false, -1, true, stmtOpaque);
            std::size_t valStart = sBegin + 2;
            if (valStart < sEnd && toks[valStart].kind == AsmTokenKind::Comma) ++valStart;
            if (valStart < sEnd) {
              dir.valueSpan = ast::SyntaxSpan{toks[valStart].span.start, toks[sEnd - 1].span.end,
                                              toks[valStart].span.line, toks[valStart].span.col};
              dir.valueText = std::string(trimSv(dir.valueSpan.slice(source)));
            }
          }
        } else if (kwLow == "%include" || kwLow == ".include") {
          dir.kind = AsmDirectiveKind::Include;
          if (sBegin + 1 < sEnd) dir.valueText = std::string(toks[sBegin + 1].text(source));
        } else if (kwLow == ".align" || kwLow == ".balign" || kwLow == ".p2align" || kwLow == "align") {
          dir.kind = AsmDirectiveKind::Align;
        } else if (kwLow == ".syntax" || kwLow == ".intel_syntax" || kwLow == ".att_syntax") {
          dir.kind = AsmDirectiveKind::Syntax;
        } else if (kwLow == ".arch" || kwLow == ".cpu" || kwLow == "bits" || kwLow == "cpu") {
          dir.kind = AsmDirectiveKind::ArchCpuBits;
        }
        dir.nodeId = prog.arena.addNode(
            (dir.kind == AsmDirectiveKind::Include || dir.kind == AsmDirectiveKind::Extern)
                ? ast::AstNodeKind::Import
                : ast::AstNodeKind::ConstDecl,
            stmtSpan, curParentNode());
        prog.directives.push_back(std::move(dir));
        prog.statements.push_back(AsmStatement{AsmStatementKind::Directive, prog.directives.size() - 1,
                                               line.lineIndex, curSecIdx, stmtSpan, stmtOpaque, curMacroIdx()});
        continue;
      }

      // 6. Instruction with structured operands.
      AsmInstruction ins;
      ins.mnemonic = std::string(toks[sBegin].text(source));
      ins.mnemonicSpan = toks[sBegin].span;
      ins.syntaxMode = toks[sBegin].syntaxMode;
      ins.sectionIndex = curSecIdx;
      ins.lineIndex = line.lineIndex;
      ins.stmtIndex = prog.statements.size();
      ins.span = stmtSpan;
      ins.isOpaque = stmtOpaque;
      ins.inMacroIndex = curMacroIdx();

      const std::string mnLow = asciiLower(ins.mnemonic);
      if (ins.syntaxMode == AsmSyntaxMode::GasAtt) {
        splitAttMnemonicSuffix(mnLow, ins.baseMnemonic, ins.attSuffix);
      } else if (dialect == AsmDialect::AArch64Gas && mnLow.starts_with("b.") && mnLow.size() > 2) {
        ins.baseMnemonic = "b";
        ins.condSuffix = mnLow.substr(2);
      } else {
        ins.baseMnemonic = mnLow;
      }
      if ((dialect == AsmDialect::AArch64Gas || dialect == AsmDialect::Arm32Gas) &&
          (mnLow == "adds" || mnLow == "subs" || mnLow == "ands" || mnLow == "bics" ||
           mnLow == "cmp" || mnLow == "cmn" || mnLow == "tst" || mnLow == "teq" ||
           mnLow == "movs" || mnLow == "orrs" || mnLow == "eors")) {
        ins.setsFlags = true;
      }

      // Split operands on top-level commas (respecting `()`, `[]`, `{}`).
      std::size_t opStart = sBegin + 1;
      int paren = 0, brack = 0, brace = 0;
      auto flushOperand = [&](std::size_t a, std::size_t b) {
        if (a >= b) return;
        AsmOperand op = parseSingleOperand(source, toks, a, b, dialect, ins.syntaxMode);
        if (op.isNumericBranchTarget) {
          addOcc(AsmSymbolRole::NumericRef, op.symbolName, op.symbolSpan, line.lineIndex,
                 false, op.numericTargetId, op.numericForward, stmtOpaque);
        } else {
          for (const AsmSymbolRefSpan& sr : op.extraSymbols) {
            const AsmSymbolRole r =
                (!op.relocPrefix.empty() || !op.relocSuffix.empty()) ? AsmSymbolRole::RelocSym
                : (op.kind == AsmOperandKind::Memory) ? AsmSymbolRole::MemorySym
                : (sr.name.starts_with("%%")) ? AsmSymbolRole::MacroLocal
                : AsmSymbolRole::OperandSym;
            addOcc(r, sr.name, sr.span, line.lineIndex, sr.isQualifiedNasmLocal, -1, true, stmtOpaque);
          }
        }
        ins.operands.push_back(std::move(op));
      };

      for (std::size_t ti = sBegin + 1; ti < sEnd; ++ti) {
        const AsmTokenKind k = toks[ti].kind;
        if (k == AsmTokenKind::LParen) ++paren;
        else if (k == AsmTokenKind::RParen && paren > 0) --paren;
        else if (k == AsmTokenKind::LBracket) ++brack;
        else if (k == AsmTokenKind::RBracket && brack > 0) --brack;
        else if (k == AsmTokenKind::LBrace) ++brace;
        else if (k == AsmTokenKind::RBrace && brace > 0) --brace;
        else if (k == AsmTokenKind::Comma && paren == 0 && brack == 0 && brace == 0) {
          flushOperand(opStart, ti);
          opStart = ti + 1;
        }
      }
      flushOperand(opStart, sEnd);

      // Detect AArch64 post-indexed writeback `ldr x1, [x0], #16`.
      if (dialect == AsmDialect::AArch64Gas && ins.operands.size() >= 3) {
        for (std::size_t oi = 0; oi + 1 < ins.operands.size(); ++oi) {
          if (ins.operands[oi].kind == AsmOperandKind::Memory &&
              !ins.operands[oi].hasPreIndexWriteback &&
              ins.operands[oi + 1].kind == AsmOperandKind::Immediate) {
            ins.operands[oi].hasPostIndexWriteback = true;
          }
        }
      }

      const ast::AstNodeKind nKind =
          (ins.baseMnemonic == "ret" || (ins.baseMnemonic == "bx" && !ins.operands.empty() &&
                                         asciiLower(ins.operands[0].regName) == "lr"))
              ? ast::AstNodeKind::ReturnStmt
          : (ins.baseMnemonic == "call" || ins.baseMnemonic == "bl" || ins.baseMnemonic == "blr" ||
             ins.baseMnemonic == "blx")
              ? ast::AstNodeKind::CallExpr
              : ast::AstNodeKind::Unknown;
      ins.nodeId = prog.arena.addNode(nKind, stmtSpan, curParentNode());
      prog.instructions.push_back(std::move(ins));
      prog.statements.push_back(AsmStatement{AsmStatementKind::Instruction, prog.instructions.size() - 1,
                                             line.lineIndex, curSecIdx, stmtSpan, stmtOpaque, curMacroIdx()});
    }
  }

  // Finalize routine boundaries from non-local code labels outside macro definitions.
  for (std::size_t li = 0; li < prog.labels.size(); ++li) {
    const AsmLabelDef& lbl = prog.labels[li];
    if (lbl.kind != AsmLabelKind::Global || lbl.macroIndex >= 0) continue;
    if (lbl.sectionIndex < prog.sections.size() && !prog.sections[lbl.sectionIndex].isCode) continue;

    AsmRoutine r;
    r.name = lbl.name;
    r.labelIndex = li;
    r.startLine = lbl.lineIndex;
    r.stmtBegin = lbl.stmtIndex;
    r.sectionIndex = lbl.sectionIndex;
    r.nodeId = lbl.nodeId;
    r.isGlobal = globalSymbols.contains(lbl.name);
    r.hasTypeFunction = funcTypeSymbols.contains(lbl.name);
    if (const auto it = sizeEndLine.find(lbl.name); it != sizeEndLine.end()) {
      r.hasSizeDirective = true;
      r.sizeLine = it->second;
    }
    prog.routines.push_back(std::move(r));
  }

  for (std::size_t ri = 0; ri < prog.routines.size(); ++ri) {
    AsmRoutine& r = prog.routines[ri];
    std::size_t endStmt = prog.statements.size();
    std::uint32_t endLine = prog.stream.lines.empty() ? r.startLine : prog.stream.lines.back().lineIndex;

    if (ri + 1 < prog.routines.size() && prog.routines[ri + 1].sectionIndex == r.sectionIndex) {
      endStmt = prog.routines[ri + 1].stmtBegin;
      endLine = (prog.routines[ri + 1].startLine > r.startLine) ? (prog.routines[ri + 1].startLine - 1) : r.startLine;
    }
    for (std::size_t si = r.stmtBegin + 1; si < endStmt; ++si) {
      if (prog.statements[si].sectionIndex != r.sectionIndex) {
        endStmt = si;
        if (prog.statements[si].lineIndex > r.startLine) {
          endLine = std::min(endLine, prog.statements[si].lineIndex - 1);
        }
        break;
      }
      if (r.hasSizeDirective && prog.statements[si].lineIndex > r.sizeLine) {
        endStmt = si;
        endLine = std::min(endLine, r.sizeLine);
        break;
      }
    }
    r.stmtEnd = endStmt;
    r.endLine = endLine;
    r.hasOpaqueRegion = prog.hasOpaqueInLines(r.startLine, r.endLine);
  }

  return prog;
}

}  // namespace gridlock::core::refactor::asm_engine
