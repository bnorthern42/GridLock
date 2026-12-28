/**
 * @file LexerLanguageRegistry.cpp
 * @brief Thread-safe declarative lexer-language registry and built-in language definitions.
 */

#include "TreeSitterLexer.hpp"
#include "CudaHipSyntaxOverlay.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gridlock::services::editor {

namespace {

[[nodiscard]] std::string toAsciiLower(std::string_view sv) {
  std::string out(sv);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

void normalizeWordTable(std::vector<std::string>& words, bool caseInsensitive) {
  if (caseInsensitive) {
    for (std::string& w : words) w = toAsciiLower(w);
  }
  std::sort(words.begin(), words.end());
  words.erase(std::unique(words.begin(), words.end()), words.end());
}

[[nodiscard]] bool isAsmRegister(std::string_view w) noexcept {
  if (!w.empty() && w[0] == '%') w.remove_prefix(1);
  if (w.size() < 2 || w.size() > 5) return false;
  const std::string low = toAsciiLower(w);
  static constexpr std::array<std::string_view, 22> kRegs = {
      "eax", "ebp", "ebx", "ecx", "edi", "edx", "eip", "esi", "esp", "fp",  "lr",
      "pc",  "rax", "rbp", "rbx", "rcx", "rdi", "rdx", "rip", "rsi", "rsp", "sp",
  };
  if (std::binary_search(kRegs.begin(), kRegs.end(), low)) return true;
  if ((low[0] == 'r' || low[0] == 'x' || low[0] == 'w' || low[0] == 'v' || low[0] == 'q' ||
       low[0] == 'd' || low[0] == 's') &&
      std::isdigit(static_cast<unsigned char>(low[1])) != 0) {
    return true;
  }
  return low.starts_with("xmm") || low.starts_with("ymm") || low.starts_with("zmm");
}

[[nodiscard]] QStringView fileBaseName(QStringView pathOrName) noexcept {
  const qsizetype slash = pathOrName.lastIndexOf(QLatin1Char('/'));
  const qsizetype bslash = pathOrName.lastIndexOf(QLatin1Char('\\'));
  const qsizetype sep = (std::max)(slash, bslash);
  return (sep >= 0) ? pathOrName.mid(sep + 1) : pathOrName;
}

[[nodiscard]] LexerLanguageSpec normalizeSpec(LexerLanguageSpec spec) {
  spec.languageId = spec.languageId.trimmed().toLower();
  if (spec.displayName.trimmed().isEmpty()) spec.displayName = spec.languageId;

  QStringList normAliases;
  for (const QString& a : spec.aliases) {
    const QString low = a.trimmed().toLower();
    if (!low.isEmpty() && !normAliases.contains(low)) normAliases.append(low);
  }
  if (!spec.languageId.isEmpty() && !normAliases.contains(spec.languageId)) {
    normAliases.prepend(spec.languageId);
  }
  spec.aliases = std::move(normAliases);

  QStringList normExts;
  for (const QString& raw : spec.extensions) {
    QString low = raw.trimmed().toLower();
    if (low.isEmpty()) continue;
    if (!low.startsWith(QLatin1Char('.'))) low.prepend(QLatin1Char('.'));
    if (low.size() > 1 && !normExts.contains(low)) normExts.append(low);
  }
  spec.extensions = std::move(normExts);

  QStringList normExact;
  for (const QString& raw : spec.exactFileNames) {
    const QString t = raw.trimmed();
    if (!t.isEmpty() && !normExact.contains(t, Qt::CaseInsensitive)) normExact.append(t);
  }
  spec.exactFileNames = std::move(normExact);

  normalizeWordTable(spec.keywords, spec.caseInsensitiveWords);
  normalizeWordTable(spec.types, spec.caseInsensitiveWords);
  normalizeWordTable(spec.directives, spec.caseInsensitiveWords);
  normalizeWordTable(spec.functions, spec.caseInsensitiveWords);
  normalizeWordTable(spec.registers, spec.caseInsensitiveWords);
  return spec;
}

[[nodiscard]] std::vector<LexerLanguageSpec> buildBuiltInSpecs() {
  const std::vector<std::string> cppKeywords = {
      "alignas", "alignof", "auto", "break", "case", "catch", "class", "co_await", "co_return",
      "co_yield", "concept", "const", "consteval", "constexpr", "continue", "default", "delete",
      "do", "else", "enum", "explicit", "false", "for", "friend", "if", "inline", "namespace",
      "new", "noexcept", "nullptr", "override", "private", "protected", "public", "requires",
      "return", "sizeof", "static", "static_assert", "struct", "switch", "template", "this",
      "throw", "true", "try", "typedef", "typename", "using", "virtual", "while",
  };
  const std::vector<std::string> cTypes = {
      "MPI_Comm", "MPI_Datatype", "MPI_Request", "MPI_Status", "bool", "char", "double", "float",
      "int", "int32_t", "int64_t", "long", "ptrdiff_t", "short", "signed", "size_t", "unsigned",
      "void",
  };

  std::vector<LexerLanguageSpec> specs;

  // 1. C
  {
    LexerLanguageSpec s;
    s.languageId = QStringLiteral("c");
    s.displayName = QStringLiteral("C");
    s.aliases = {QStringLiteral("c")};
    s.extensions = {QStringLiteral(".c")};
    s.editorLanguage = EditorLanguage::C;
    s.lineCommentPrefixes = {QStringLiteral("//")};
    s.blockCommentOpen = QStringLiteral("/*");
    s.blockCommentClose = QStringLiteral("*/");
    s.cHashPreprocessor = true;
    s.suffixUnderscoreTType = true;
    s.keywords = cppKeywords;
    s.types = cTypes;
    specs.push_back(std::move(s));
  }

  // 2. C++ (+ lightweight CUDA / HIP overlays without duplicating C++ rules)
  {
    LexerLanguageSpec s;
    s.languageId = QStringLiteral("cpp");
    s.displayName = QStringLiteral("C++");
    s.aliases = {QStringLiteral("cpp"), QStringLiteral("c++"), QStringLiteral("cxx"),
                 QStringLiteral("cc"), QStringLiteral("hpp"), QStringLiteral("h")};
    s.extensions = {QStringLiteral(".cpp"), QStringLiteral(".cxx"), QStringLiteral(".cc"),
                    QStringLiteral(".c++"), QStringLiteral(".hpp"), QStringLiteral(".hxx"),
                    QStringLiteral(".hh"), QStringLiteral(".h")};
    s.editorLanguage = EditorLanguage::Cpp;
    s.lineCommentPrefixes = {QStringLiteral("//")};
    s.blockCommentOpen = QStringLiteral("/*");
    s.blockCommentClose = QStringLiteral("*/");
    s.cHashPreprocessor = true;
    s.suffixUnderscoreTType = true;
    s.keywords = cppKeywords;
    s.types = cTypes;
    LexerLanguageSpec cudaSpec = detail::makeCudaOverlaySpec(s);
    LexerLanguageSpec hipSpec = detail::makeHipOverlaySpec(s);
    specs.push_back(std::move(s));
    specs.push_back(std::move(cudaSpec));
    specs.push_back(std::move(hipSpec));
  }

  // 3. Fortran
  {
    LexerLanguageSpec s;
    s.languageId = QStringLiteral("fortran");
    s.displayName = QStringLiteral("Fortran");
    s.aliases = {QStringLiteral("fortran"), QStringLiteral("f90"), QStringLiteral("f95"),
                 QStringLiteral("f03"), QStringLiteral("f08"), QStringLiteral("f77"),
                 QStringLiteral("f")};
    s.extensions = {QStringLiteral(".f"), QStringLiteral(".for"), QStringLiteral(".f77"),
                    QStringLiteral(".f90"), QStringLiteral(".f95"), QStringLiteral(".f03"),
                    QStringLiteral(".f08")};
    s.editorLanguage = EditorLanguage::Fortran;
    s.lineCommentPrefixes = {QStringLiteral("!")};
    s.caseInsensitiveWords = true;
    s.keywords = {
        "allocatable", "call", "contains", "do", "else", "elseif", "end", "function", "if",
        "implicit", "intent", "module", "none", "only", "program", "return", "subroutine",
        "then", "use",
    };
    s.types = {"character", "complex", "double", "integer", "logical", "real"};
    specs.push_back(std::move(s));
  }

  // 4. Lua
  {
    LexerLanguageSpec s;
    s.languageId = QStringLiteral("lua");
    s.displayName = QStringLiteral("Lua");
    s.aliases = {QStringLiteral("lua")};
    s.extensions = {QStringLiteral(".lua")};
    s.editorLanguage = EditorLanguage::Lua;
    s.lineCommentPrefixes = {QStringLiteral("--")};
    s.blockCommentOpen = QStringLiteral("--[[");
    s.blockCommentClose = QStringLiteral("]]");
    s.keywords = {
        "and", "break", "do", "else", "elseif", "end", "false", "for", "function", "goto", "if",
        "in", "local", "nil", "not", "or", "repeat", "return", "then", "true", "until", "while",
    };
    specs.push_back(std::move(s));
  }

  // 5. Assembly (GAS / generic .s / .S / .asm / .inc)
  {
    LexerLanguageSpec s;
    s.languageId = QStringLiteral("assembly");
    s.displayName = QStringLiteral("Assembly");
    s.aliases = {QStringLiteral("assembly"), QStringLiteral("asm"), QStringLiteral("s")};
    s.extensions = {QStringLiteral(".s"), QStringLiteral(".asm"), QStringLiteral(".inc")};
    s.editorLanguage = EditorLanguage::Assembly;
    s.lineCommentPrefixes = {QStringLiteral("//"), QStringLiteral(";"), QStringLiteral("#")};
    s.blockCommentOpen = QStringLiteral("/*");
    s.blockCommentClose = QStringLiteral("*/");
    s.cHashPreprocessor = true;
    s.asmConditionalHashPreproc = true;
    s.asmDotDirective = true;
    s.asmHashImmediate = true;
    s.asmPercentRegister = true;
    s.asmDollarImmediate = true;
    s.highlightCallIdentifiers = false;
    s.caseInsensitiveWords = true;
    s.keywords = {
        "add", "addq", "adr", "adrp", "and", "asr", "b", "bl", "call", "cbnz", "cbz", "cmp",
        "eor", "imul", "int", "je", "jg", "jge", "jl", "jle", "jmp", "jne", "jnz", "jz",
        "ldp", "ldr", "lea", "leave", "lsl", "lsr", "mov", "movl", "movq", "mul", "nop", "or",
        "orr", "pop", "push", "ret", "sar", "shl", "shr", "stp", "str", "sub", "svc", "syscall",
    };
    s.customRegisterPredicate = isAsmRegister;
    specs.push_back(std::move(s));
  }

  // 6. NASM (bespoke Intel/NASM dialect line tokenizer)
  {
    LexerLanguageSpec s;
    s.languageId = QStringLiteral("nasm");
    s.displayName = QStringLiteral("NASM");
    s.aliases = {QStringLiteral("nasm")};
    s.extensions = {QStringLiteral(".nasm")};
    s.editorLanguage = EditorLanguage::Nasm;
    s.customLineTokenizer = [](std::string_view line, size_t, LexerLineState&,
                               std::vector<HighlightSpan>& out) {
      detail::lex_nasm_line(line, out);
    };
    specs.push_back(std::move(s));
  }

  // 7. Markdown (bespoke multi-line fence + inline emphasis tokenizer)
  {
    LexerLanguageSpec s;
    s.languageId = QStringLiteral("markdown");
    s.displayName = QStringLiteral("Markdown");
    s.aliases = {QStringLiteral("markdown"), QStringLiteral("md")};
    s.extensions = {QStringLiteral(".md"), QStringLiteral(".markdown"), QStringLiteral(".mdx"),
                    QStringLiteral(".mkd")};
    s.editorLanguage = EditorLanguage::Markdown;
    s.isDataDoc = true;
    s.customLineTokenizer = [](std::string_view line, size_t, LexerLineState& state,
                               std::vector<HighlightSpan>& out) {
      detail::lex_markdown_line(line, state, out);
    };
    specs.push_back(std::move(s));
  }

  // 7b. Org-mode (headings, TODO/tags, planning/timestamps, drawers, blocks & src-block injection)
  {
    LexerLanguageSpec s;
    s.languageId = QStringLiteral("org");
    s.displayName = QStringLiteral("Org");
    s.aliases = {QStringLiteral("org"), QStringLiteral("org-mode"), QStringLiteral("orgmode"),
                 QStringLiteral("org_archive")};
    s.extensions = {QStringLiteral(".org"), QStringLiteral(".org_archive")};
    s.editorLanguage = EditorLanguage::Org;
    s.isDataDoc = true;
    s.lineCommentPrefixes = {QStringLiteral("#")};
    s.customLineTokenizer = [](std::string_view line, size_t lineIdx, LexerLineState& state,
                               std::vector<HighlightSpan>& out) {
      detail::lex_org_line(line, lineIdx, state, out);
    };
    specs.push_back(std::move(s));
  }

  // 8. Odin
  {
    LexerLanguageSpec s;
    s.languageId = QStringLiteral("odin");
    s.displayName = QStringLiteral("Odin");
    s.aliases = {QStringLiteral("odin")};
    s.extensions = {QStringLiteral(".odin")};
    s.editorLanguage = EditorLanguage::Odin;
    s.lineCommentPrefixes = {QStringLiteral("//")};
    s.blockCommentOpen = QStringLiteral("/*");
    s.blockCommentClose = QStringLiteral("*/");
    s.odinDirectiveHash = true;
    s.keywords = {
        "auto_cast", "bit_set", "break", "case", "cast", "context", "continue", "defer",
        "distinct", "do", "else", "enum", "fallthrough", "for", "foreign", "if", "import", "in",
        "map", "package", "proc", "return", "struct", "switch", "transmute", "union", "using",
        "when", "where",
    };
    s.types = {
        "any", "b16", "b32", "b64", "b8", "bool", "byte", "cstring", "f16", "f32", "f64",
        "i16", "i32", "i64", "i8", "int", "rawptr", "rune", "string", "u16", "u32", "u64",
        "u8", "uint", "uintptr",
    };
    specs.push_back(std::move(s));
  }

  // 9. Zig / ZON
  {
    LexerLanguageSpec s;
    s.languageId = QStringLiteral("zig");
    s.displayName = QStringLiteral("Zig");
    s.aliases = {QStringLiteral("zig"), QStringLiteral("zon")};
    s.extensions = {QStringLiteral(".zig.zon"), QStringLiteral(".zig"), QStringLiteral(".zon")};
    s.editorLanguage = EditorLanguage::Zig;
    s.lineCommentPrefixes = {QStringLiteral("//")};
    s.zigBuiltinAt = true;
    s.keywords = {
        "align", "and", "asm", "async", "await", "break", "catch", "comptime", "const",
        "continue", "defer", "else", "enum", "errdefer", "error", "export", "extern", "false",
        "fn", "for", "if", "inline", "null", "or", "orelse", "packed", "pub", "return", "struct",
        "switch", "test", "true", "try", "undefined", "union", "var", "while",
    };
    s.types = {
        "anyerror", "anyframe", "anyopaque", "anytype", "bool", "comptime_float", "comptime_int",
        "f16", "f32", "f64", "i16", "i32", "i64", "i8", "isize", "noreturn", "type", "u16",
        "u32", "u64", "u8", "usize", "void",
    };
    specs.push_back(std::move(s));
  }

  // 10. Rust
  {
    LexerLanguageSpec s;
    s.languageId = QStringLiteral("rust");
    s.displayName = QStringLiteral("Rust");
    s.aliases = {QStringLiteral("rust"), QStringLiteral("rs")};
    s.extensions = {QStringLiteral(".rs")};
    s.editorLanguage = EditorLanguage::Rust;
    s.lineCommentPrefixes = {QStringLiteral("//")};
    s.blockCommentOpen = QStringLiteral("/*");
    s.blockCommentClose = QStringLiteral("*/");
    s.rustAttributeHash = true;
    s.keywords = {
        "as", "async", "await", "break", "const", "continue", "crate", "dyn", "else", "enum",
        "extern", "false", "fn", "for", "if", "impl", "in", "let", "loop", "match", "mod",
        "move", "mut", "pub", "ref", "return", "self", "static", "struct", "super", "trait",
        "true", "type", "unsafe", "use", "where", "while",
    };
    s.types = {
        "Option", "Result", "Self", "String", "Vec", "bool", "char", "f32", "f64", "i128",
        "i16", "i32", "i64", "i8", "isize", "str", "u128", "u16", "u32", "u64", "u8", "usize",
    };
    specs.push_back(std::move(s));
  }

  // 11. TOML
  {
    LexerLanguageSpec s;
    s.languageId = QStringLiteral("toml");
    s.displayName = QStringLiteral("TOML");
    s.aliases = {QStringLiteral("toml")};
    s.extensions = {QStringLiteral(".toml")};
    s.editorLanguage = EditorLanguage::Toml;
    s.isDataDoc = true;
    s.customLineTokenizer = [](std::string_view line, size_t, LexerLineState&,
                               std::vector<HighlightSpan>& out) {
      detail::lex_toml_line(line, out);
    };
    specs.push_back(std::move(s));
  }

  // 12. YAML
  {
    LexerLanguageSpec s;
    s.languageId = QStringLiteral("yaml");
    s.displayName = QStringLiteral("YAML");
    s.aliases = {QStringLiteral("yaml"), QStringLiteral("yml")};
    s.extensions = {QStringLiteral(".yaml"), QStringLiteral(".yml")};
    s.editorLanguage = EditorLanguage::Yaml;
    s.isDataDoc = true;
    s.customLineTokenizer = [](std::string_view line, size_t, LexerLineState&,
                               std::vector<HighlightSpan>& out) {
      detail::lex_yaml_line(line, out);
    };
    specs.push_back(std::move(s));
  }

  // 13. CSV / TSV
  {
    LexerLanguageSpec s;
    s.languageId = QStringLiteral("csv");
    s.displayName = QStringLiteral("CSV / TSV");
    s.aliases = {QStringLiteral("csv"), QStringLiteral("tsv")};
    s.extensions = {QStringLiteral(".csv"), QStringLiteral(".tsv")};
    s.editorLanguage = EditorLanguage::Csv;
    s.isDataDoc = true;
    s.customLineTokenizer = [](std::string_view line, size_t lineIdx, LexerLineState&,
                               std::vector<HighlightSpan>& out) {
      detail::lex_csv_line(line, lineIdx, out);
    };
    specs.push_back(std::move(s));
  }

  // 14-18. Lightweight script/config dialects (available for embedded injections & registry lookups
  //        while leaving legacy EditorLanguage::PlainText unchanged for TreeSitterService enum APIs).
  {
    LexerLanguageSpec s;
    s.languageId = QStringLiteral("python");
    s.displayName = QStringLiteral("Python");
    s.aliases = {QStringLiteral("python"), QStringLiteral("py")};
    s.extensions = {QStringLiteral(".py"), QStringLiteral(".pyi")};
    s.lineCommentPrefixes = {QStringLiteral("#")};
    s.pythonDecoratorAt = true;
    s.operatorChars.clear();
    s.keywords = {
        "False", "None", "True", "and", "as", "assert", "async", "await", "break", "class",
        "continue", "def", "del", "elif", "else", "except", "finally", "for", "from", "global",
        "if", "import", "in", "is", "lambda", "nonlocal", "not", "or", "pass", "raise", "return",
        "try", "while", "with", "yield",
    };
    s.types = {
        "bool", "bytes", "dict", "float", "int", "list", "object", "range", "set", "str",
        "tuple", "type", "Any", "Optional",
    };
    specs.push_back(std::move(s));
  }
  {
    LexerLanguageSpec s;
    s.languageId = QStringLiteral("shell");
    s.displayName = QStringLiteral("Shell (POSIX/Bash/Zsh)");
    s.aliases = {QStringLiteral("shell"), QStringLiteral("sh"), QStringLiteral("bash"),
                 QStringLiteral("zsh"), QStringLiteral("ksh"), QStringLiteral("dash"),
                 QStringLiteral("ash"), QStringLiteral("mksh"), QStringLiteral("posix"),
                 QStringLiteral("shellscript")};
    s.extensions = {QStringLiteral(".sh"), QStringLiteral(".bash"), QStringLiteral(".zsh"),
                    QStringLiteral(".ksh"), QStringLiteral(".dash"), QStringLiteral(".ash"),
                    QStringLiteral(".mksh"), QStringLiteral(".ebuild"), QStringLiteral(".install")};
    s.exactFileNames = {QStringLiteral(".bashrc"),      QStringLiteral(".bash_profile"),
                        QStringLiteral(".bash_login"),  QStringLiteral(".bash_logout"),
                        QStringLiteral(".bash_aliases"),QStringLiteral(".profile"),
                        QStringLiteral(".zshrc"),       QStringLiteral(".zshenv"),
                        QStringLiteral(".zprofile"),    QStringLiteral(".zlogin"),
                        QStringLiteral(".zlogout"),     QStringLiteral(".kshrc"),
                        QStringLiteral("PKGBUILD")};
    s.editorLanguage = EditorLanguage::ShellPosix;
    s.lineCommentPrefixes = {QStringLiteral("#")};
    s.customLineTokenizer = [](std::string_view line, size_t lineIdx, LexerLineState& st,
                               std::vector<HighlightSpan>& out) {
      detail::lex_shell_posix_line(line, lineIdx, st, out);
    };
    specs.push_back(std::move(s));
  }
  {
    LexerLanguageSpec s;
    s.languageId = QStringLiteral("fish");
    s.displayName = QStringLiteral("Fish");
    s.aliases = {QStringLiteral("fish"), QStringLiteral("fishshell")};
    s.extensions = {QStringLiteral(".fish")};
    s.exactFileNames = {QStringLiteral("config.fish"), QStringLiteral("fish_variables")};
    s.editorLanguage = EditorLanguage::Fish;
    s.lineCommentPrefixes = {QStringLiteral("#")};
    s.customLineTokenizer = [](std::string_view line, size_t lineIdx, LexerLineState& st,
                               std::vector<HighlightSpan>& out) {
      detail::lex_shell_fish_line(line, lineIdx, st, out);
    };
    specs.push_back(std::move(s));
  }
  {
    LexerLanguageSpec s;
    s.languageId = QStringLiteral("csh");
    s.displayName = QStringLiteral("C Shell (csh/tcsh)");
    s.aliases = {QStringLiteral("csh"), QStringLiteral("tcsh"), QStringLiteral("cshell")};
    s.extensions = {QStringLiteral(".csh"), QStringLiteral(".tcsh")};
    s.exactFileNames = {QStringLiteral(".cshrc"), QStringLiteral(".tcshrc"),
                        QStringLiteral(".login"), QStringLiteral(".logout"),
                        QStringLiteral("csh.cshrc"), QStringLiteral("csh.login")};
    s.editorLanguage = EditorLanguage::Csh;
    s.lineCommentPrefixes = {QStringLiteral("#")};
    s.customLineTokenizer = [](std::string_view line, size_t lineIdx, LexerLineState& st,
                               std::vector<HighlightSpan>& out) {
      detail::lex_shell_csh_line(line, lineIdx, st, out);
    };
    specs.push_back(std::move(s));
  }
  {
    LexerLanguageSpec s;
    s.languageId = QStringLiteral("makefile");
    s.displayName = QStringLiteral("Makefile");
    s.aliases = {QStringLiteral("makefile"), QStringLiteral("make"), QStringLiteral("gnumake"),
                 QStringLiteral("gmake"), QStringLiteral("mk")};
    s.extensions = {QStringLiteral(".mk"), QStringLiteral(".mak"), QStringLiteral(".make")};
    s.exactFileNames = {QStringLiteral("Makefile"),      QStringLiteral("makefile"),
                        QStringLiteral("GNUmakefile"),   QStringLiteral("Makefile.am"),
                        QStringLiteral("Makefile.in"),   QStringLiteral("Makefile.inc"),
                        QStringLiteral("Makefile.defs"), QStringLiteral("Makefile.rules")};
    s.editorLanguage = EditorLanguage::Makefile;
    s.lineCommentPrefixes = {QStringLiteral("#")};
    s.customLineTokenizer = [](std::string_view line, size_t lineIdx, LexerLineState& st,
                               std::vector<HighlightSpan>& out) {
      detail::lex_makefile_line(line, lineIdx, st, out);
    };
    specs.push_back(std::move(s));
  }
  {
    LexerLanguageSpec s;
    s.languageId = QStringLiteral("json");
    s.displayName = QStringLiteral("JSON");
    s.aliases = {QStringLiteral("json")};
    s.extensions = {QStringLiteral(".json")};
    s.jsonKeyStrings = true;
    s.highlightCallIdentifiers = false;
    s.operatorChars.clear();
    s.keywords = {"false", "null", "true"};
    specs.push_back(std::move(s));
  }
  {
    LexerLanguageSpec s;
    s.languageId = QStringLiteral("sql");
    s.displayName = QStringLiteral("SQL");
    s.aliases = {QStringLiteral("sql")};
    s.extensions = {QStringLiteral(".sql")};
    s.lineCommentPrefixes = {QStringLiteral("--")};
    s.caseInsensitiveWords = true;
    s.highlightCallIdentifiers = false;
    s.operatorChars.clear();
    s.keywords = {
        "and", "as", "by", "create", "delete", "from", "group", "insert", "into", "join",
        "limit", "not", "null", "or", "order", "select", "update", "where",
    };
    specs.push_back(std::move(s));
  }
  {
    LexerLanguageSpec s;
    s.languageId = QStringLiteral("cmake");
    s.displayName = QStringLiteral("CMake");
    s.aliases = {QStringLiteral("cmake")};
    s.extensions = {QStringLiteral(".cmake")};
    s.exactFileNames = {QStringLiteral("CMakeLists.txt")};
    s.lineCommentPrefixes = {QStringLiteral("#")};
    s.caseInsensitiveWords = true;
    s.highlightCallIdentifiers = false;
    s.operatorChars.clear();
    s.functions = {
        "add_custom_target", "add_executable", "add_library", "cmake_minimum_required", "else",
        "elseif", "endforeach", "endif", "find_package", "foreach", "if", "include", "option",
        "project", "set", "target_link_libraries",
    };
    specs.push_back(std::move(s));
  }
  {
    LexerLanguageSpec s;
    s.languageId = QStringLiteral("meson");
    s.displayName = QStringLiteral("Meson");
    s.aliases = {QStringLiteral("meson")};
    s.exactFileNames = {QStringLiteral("meson.build"), QStringLiteral("meson_options.txt")};
    s.lineCommentPrefixes = {QStringLiteral("#")};
    s.operatorChars.clear();
    s.keywords = {"and", "elif", "else", "endforeach", "endif", "false", "foreach", "if", "in",
                  "not", "or", "true"};
    s.functions = {"dependency", "executable", "files", "include_directories", "library",
                   "message", "option", "project", "shared_library", "static_library", "subdir",
                   "test"};
    specs.push_back(std::move(s));
  }

  return specs;
}

}  // namespace

LexerLanguageRegistry& LexerLanguageRegistry::instance() {
  static LexerLanguageRegistry s_instance;
  return s_instance;
}

void LexerLanguageRegistry::registerBuiltInLexerLanguages() {
  auto& reg = instance();
  std::scoped_lock lock(reg.m_mutex);
  reg.ensureBuiltInsLocked();
}

void LexerLanguageRegistry::ensureBuiltInsLocked() {
  if (m_builtInsRegistered) return;
  m_builtInsRegistered = true;
  for (LexerLanguageSpec& spec : buildBuiltInSpecs()) {
    upsertLocked(std::move(spec));
  }
}

void LexerLanguageRegistry::upsertLocked(LexerLanguageSpec rawSpec) {
  LexerLanguageSpec norm = normalizeSpec(std::move(rawSpec));
  if (norm.languageId.isEmpty()) return;
  auto ptr = std::make_shared<const LexerLanguageSpec>(std::move(norm));
  const uint64_t ord = m_nextOrder++;
  for (auto& e : m_entries) {
    if (e.spec && e.spec->languageId == ptr->languageId) {
      e.spec = std::move(ptr);
      e.order = ord;
      return;
    }
  }
  m_entries.push_back(Entry{std::move(ptr), ord});
}

bool LexerLanguageRegistry::registerLanguage(LexerLanguageSpec spec) {
  if (spec.languageId.trimmed().isEmpty()) return false;
  std::scoped_lock lock(m_mutex);
  ensureBuiltInsLocked();
  upsertLocked(std::move(spec));
  return true;
}

bool LexerLanguageRegistry::unregisterLanguage(QStringView id) {
  const QString key = id.trimmed().toString().toLower();
  if (key.isEmpty()) return false;
  std::scoped_lock lock(m_mutex);
  ensureBuiltInsLocked();
  const size_t before = m_entries.size();
  m_entries.erase(
      std::remove_if(m_entries.begin(), m_entries.end(),
                     [&](const Entry& e) { return e.spec && e.spec->languageId == key; }),
      m_entries.end());
  return m_entries.size() != before;
}

std::shared_ptr<const LexerLanguageSpec> LexerLanguageRegistry::findById(QStringView id) const {
  const QString key = id.trimmed().toString().toLower();
  if (key.isEmpty()) return nullptr;
  std::scoped_lock lock(m_mutex);
  const_cast<LexerLanguageRegistry*>(this)->ensureBuiltInsLocked();
  for (const auto& e : m_entries) {
    if (e.spec && e.spec->languageId == key) return e.spec;
  }
  return nullptr;
}

std::shared_ptr<const LexerLanguageSpec> LexerLanguageRegistry::findByAlias(
    QStringView alias) const {
  const QString key = alias.trimmed().toString().toLower();
  if (key.isEmpty()) return nullptr;
  std::scoped_lock lock(m_mutex);
  const_cast<LexerLanguageRegistry*>(this)->ensureBuiltInsLocked();

  // Exact languageId match takes precedence, then latest matching alias.
  for (const auto& e : m_entries) {
    if (e.spec && e.spec->languageId == key) return e.spec;
  }
  const Entry* best = nullptr;
  for (const auto& e : m_entries) {
    if (!e.spec) continue;
    for (const QString& a : e.spec->aliases) {
      if (a == key) {
        if (!best || e.order > best->order) best = &e;
        break;
      }
    }
  }
  return best ? best->spec : nullptr;
}

std::shared_ptr<const LexerLanguageSpec> LexerLanguageRegistry::findByExtension(
    QStringView extOrPath) const {
  const QString trimmed = extOrPath.trimmed().toString();
  if (trimmed.isEmpty()) return nullptr;

  std::scoped_lock lock(m_mutex);
  const_cast<LexerLanguageRegistry*>(this)->ensureBuiltInsLocked();

  // Handle bare extension queries (e.g., `".rs"`, `"rs"`, `".zig.zon"`).
  if (!trimmed.contains(QLatin1Char('/')) && !trimmed.contains(QLatin1Char('\\'))) {
    QString asExt = trimmed.toLower();
    if (!asExt.startsWith(QLatin1Char('.'))) asExt.prepend(QLatin1Char('.'));
    const Entry* exactExt = nullptr;
    for (const auto& e : m_entries) {
      if (!e.spec) continue;
      for (const QString& ext : e.spec->extensions) {
        if (ext == asExt) {
          if (!exactExt || e.order > exactExt->order) exactExt = &e;
          break;
        }
      }
    }
    if (exactExt) return exactExt->spec;
  }

  // Otherwise resolve longest matching extension suffix from filename.
  const QString base = fileBaseName(trimmed).toString().toLower();
  const Entry* best = nullptr;
  qsizetype bestLen = -1;
  for (const auto& e : m_entries) {
    if (!e.spec) continue;
    for (const QString& ext : e.spec->extensions) {
      if (base.size() <= ext.size()) continue;
      if (base.endsWith(ext)) {
        if (!best || ext.size() > bestLen ||
            (ext.size() == bestLen && e.order > best->order)) {
          best = &e;
          bestLen = ext.size();
        }
      }
    }
  }
  return best ? best->spec : nullptr;
}

std::shared_ptr<const LexerLanguageSpec> LexerLanguageRegistry::findByEditorLanguage(
    EditorLanguage lang) const {
  if (lang == EditorLanguage::PlainText) return nullptr;
  std::scoped_lock lock(m_mutex);
  const_cast<LexerLanguageRegistry*>(this)->ensureBuiltInsLocked();
  for (const auto& e : m_entries) {
    if (e.spec && e.spec->editorLanguage == lang) return e.spec;
  }
  return nullptr;
}

std::shared_ptr<const LexerLanguageSpec> LexerLanguageRegistry::detectLanguage(
    QStringView pathOrFileName) const {
  const QStringView baseView = fileBaseName(pathOrFileName.trimmed());
  if (baseView.isEmpty()) return nullptr;
  const QString baseLower = baseView.toString().toLower();

  std::scoped_lock lock(m_mutex);
  const_cast<LexerLanguageRegistry*>(this)->ensureBuiltInsLocked();

  // Tier 1: Exact filename match (latest registration breaks ties).
  const Entry* bestExact = nullptr;
  for (const auto& e : m_entries) {
    if (!e.spec) continue;
    for (const QString& exact : e.spec->exactFileNames) {
      if (baseView.compare(exact, Qt::CaseInsensitive) == 0) {
        if (!bestExact || e.order > bestExact->order) bestExact = &e;
        break;
      }
    }
  }
  if (bestExact) return bestExact->spec;

  // Tier 2 & 3: Longest matching extension suffix (compound > single).
  const Entry* bestExt = nullptr;
  qsizetype bestLen = -1;
  for (const auto& e : m_entries) {
    if (!e.spec) continue;
    for (const QString& ext : e.spec->extensions) {
      if (baseLower.size() <= ext.size()) continue;
      if (baseLower.endsWith(ext)) {
        if (!bestExt || ext.size() > bestLen ||
            (ext.size() == bestLen && e.order > bestExt->order)) {
          bestExt = &e;
          bestLen = ext.size();
        }
      }
    }
  }
  return bestExt ? bestExt->spec : nullptr;
}

std::shared_ptr<const LexerLanguageSpec> LexerLanguageRegistry::detectLanguageFromShebang(
    std::string_view firstLine) const {
  if (firstLine.size() < 2 || firstLine[0] != '#' || firstLine[1] != '!') return nullptr;
  std::string_view rest = firstLine.substr(2);
  while (!rest.empty() && (rest.back() == '\r' || rest.back() == '\n')) rest.remove_suffix(1);

  auto nextToken = [](std::string_view& sv) -> std::string_view {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) sv.remove_prefix(1);
    if (sv.empty()) return {};
    size_t i = 0;
    while (i < sv.size() && sv[i] != ' ' && sv[i] != '\t') ++i;
    const std::string_view tok = sv.substr(0, i);
    sv.remove_prefix(i);
    return tok;
  };
  auto baseName = [](std::string_view tok) -> std::string_view {
    const size_t slash = tok.find_last_of('/');
    return (slash == std::string_view::npos) ? tok : tok.substr(slash + 1);
  };

  std::string_view interp = baseName(nextToken(rest));
  if (interp.empty()) return nullptr;

  if (interp == "env") {
    while (true) {
      const std::string_view tok = nextToken(rest);
      if (tok.empty()) return nullptr;
      if (tok == "--") {
        interp = baseName(nextToken(rest));
        break;
      }
      if (tok == "-u" || tok == "-C" || tok == "-P") {
        (void)nextToken(rest);
        continue;
      }
      if (tok.front() == '-') {
        // Skip env flags like `-S`, `-i`, `-0`, `-v`, `--ignore-environment`, `--chdir=...`.
        continue;
      }
      if (tok.find('=') != std::string_view::npos) {
        // Skip `VAR=VALUE` environment assignments passed to `env`.
        continue;
      }
      interp = baseName(tok);
      break;
    }
  }
  if (interp.empty()) return nullptr;

  std::string lower(interp);
  std::transform(lower.begin(), lower.end(), lower.begin(),
                 [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });

  QString langId;
  if (lower == "sh" || lower == "bash" || lower == "rbash" || lower == "zsh" || lower == "rzsh" ||
      lower == "ksh" || lower == "ksh93" || lower == "mksh" || lower == "pdksh" ||
      lower == "dash" || lower == "ash") {
    langId = QStringLiteral("shell");
  } else if (lower == "fish") {
    langId = QStringLiteral("fish");
  } else if (lower == "csh" || lower == "tcsh") {
    langId = QStringLiteral("csh");
  } else if (lower == "make" || lower == "gmake") {
    langId = QStringLiteral("makefile");
  } else {
    return nullptr;
  }
  return findById(langId);
}

std::shared_ptr<const LexerLanguageSpec> LexerLanguageRegistry::detectLanguage(
    QStringView pathOrFileName,
    std::string_view firstLine) const {
  if (auto spec = detectLanguage(pathOrFileName)) return spec;
  return detectLanguageFromShebang(firstLine);
}

QStringList LexerLanguageRegistry::registeredLanguages() const {
  std::scoped_lock lock(m_mutex);
  const_cast<LexerLanguageRegistry*>(this)->ensureBuiltInsLocked();
  QStringList ids;
  ids.reserve(static_cast<qsizetype>(m_entries.size()));
  for (const auto& e : m_entries) {
    if (e.spec) ids.append(e.spec->languageId);
  }
  return ids;
}

}  // namespace gridlock::services::editor
