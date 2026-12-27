/**
 * @file ProjectScaffolderToolchainTemplates.cpp
 * @brief Starter source and build-manifest generators for C++23, Fortran FPM, Rust, Odin, Zig,
 *        Bazel, Ninja, Xmake, Autotools, Generic Script, and optional Spack environments.
 */

#include "ProjectScaffolderTemplates.hpp"

namespace gridlock::core::detail {

namespace {

QString buildCpp23Source(const QString& targetId) {
  return QStringLiteral(
             "#include <cstdio>\n"
             "#include <numeric>\n"
             "#include <vector>\n"
             "\n"
             "int main() {\n"
             "  const std::vector<double> values = {1.5, 2.5, 3.5, 4.5};\n"
             "  const double total = std::accumulate(values.begin(), values.end(), 0.0);\n"
             "  std::printf(\"[%1] count=%zu total=%.2f\\n\", values.size(), total);\n"
             "  return 0;\n"
             "}\n")
      .arg(targetId);
}

QString buildFortranFpmMain(const QString& targetId) {
  return QStringLiteral(
             "program %1_app\n"
             "  use iso_fortran_env, only: real64\n"
             "  use %1_mod, only: compute_norm\n"
             "  implicit none\n"
             "\n"
             "  real(real64) :: vec(4), result\n"
             "  vec = [1.0_real64, 2.0_real64, 3.0_real64, 4.0_real64]\n"
             "  result = compute_norm(vec)\n"
             "  print '(A,F8.3)', '[%1] norm=', result\n"
             "end program %1_app\n")
      .arg(targetId);
}

QString buildFortranFpmModule(const QString& targetId) {
  return QStringLiteral(
             "module %1_mod\n"
             "  use iso_fortran_env, only: real64\n"
             "  implicit none\n"
             "  private\n"
             "  public :: compute_norm\n"
             "contains\n"
             "  pure real(real64) function compute_norm(x) result(res)\n"
             "    real(real64), intent(in) :: x(:)\n"
             "    res = sqrt(sum(x * x))\n"
             "  end function compute_norm\n"
             "end module %1_mod\n")
      .arg(targetId);
}

QString buildFortranFpmTest(const QString& targetId) {
  return QStringLiteral(
             "program check_%1\n"
             "  use iso_fortran_env, only: real64\n"
             "  use %1_mod, only: compute_norm\n"
             "  implicit none\n"
             "\n"
             "  real(real64) :: val\n"
             "  val = compute_norm([3.0_real64, 4.0_real64])\n"
             "  if (abs(val - 5.0_real64) > 1.0e-12_real64) error stop 1\n"
             "  print '(A)', 'PASS'\n"
             "end program check_%1\n")
      .arg(targetId);
}

QString buildRustSource(const QString& targetId) {
  return QStringLiteral(
             "fn weighted_sum(values: &[f64]) -> f64 {\n"
             "    values.iter().enumerate().map(|(i, v)| (i as f64 + 1.0) * v).sum()\n"
             "}\n"
             "\n"
             "fn main() {\n"
             "    let samples = [1.5_f64, 2.5, 3.5, 4.5];\n"
             "    let total = weighted_sum(&samples);\n"
             "    println!(\"[%1] samples={} weighted_sum={:.2}\", samples.len(), total);\n"
             "}\n"
             "\n"
             "#[cfg(test)]\n"
             "mod tests {\n"
             "    use super::*;\n"
             "\n"
             "    #[test]\n"
             "    fn checks_weighted_sum() {\n"
             "        assert!((weighted_sum(&[1.0, 2.0, 3.0]) - 14.0).abs() < 1e-12);\n"
             "    }\n"
             "}\n")
      .arg(targetId);
}

QString buildOdinSource(const QString& targetId) {
  return QStringLiteral(
             "package main\n"
             "\n"
             "import \"core:fmt\"\n"
             "\n"
             "sum_slice :: proc(values: []f64) -> f64 {\n"
             "    total := 0.0\n"
             "    for v in values {\n"
             "        total += v\n"
             "    }\n"
             "    return total\n"
             "}\n"
             "\n"
             "main :: proc() {\n"
             "    samples := [?]f64{1.5, 2.5, 3.5, 4.5}\n"
             "    total := sum_slice(samples[:])\n"
             "    fmt.printf(\"[%1] count=%d total=%.2f\\n\", len(samples), total)\n"
             "}\n")
      .arg(targetId);
}

QString buildZigSource(const QString& targetId) {
  return QStringLiteral(
             "const std = @import(\"std\");\n"
             "\n"
             "fn sumSlice(values: []const f64) f64 {\n"
             "    var total: f64 = 0.0;\n"
             "    for (values) |v| {\n"
             "        total += v;\n"
             "    }\n"
             "    return total;\n"
             "}\n"
             "\n"
             "pub fn main() void {\n"
             "    const samples = [_]f64{ 1.5, 2.5, 3.5, 4.5 };\n"
             "    const total = sumSlice(&samples);\n"
             "    std.debug.print(\"[%1] count={d} total={d:.2}\\n\", .{ samples.len, total });\n"
             "}\n"
             "\n"
             "test \"sumSlice basic\" {\n"
             "    const samples = [_]f64{ 1.0, 2.0, 3.0 };\n"
             "    try std.testing.expectApproxEqAbs(@as(f64, 6.0), sumSlice(&samples), 1e-12);\n"
             "}\n")
      .arg(targetId);
}

QString buildBazelModule(ProjectTemplateId tmpl, const QString& targetId) {
  if (tmpl == ProjectTemplateId::RustCargo) {
    return QStringLiteral(
               "module(\n"
               "    name = \"%1\",\n"
               "    version = \"0.1.0\",\n"
               ")\n"
               "\n"
               "# Uncomment and pin rules_rust when enabling Bazel Rust builds:\n"
               "# bazel_dep(name = \"rules_rust\", version = \"0.56.0\")\n")
        .arg(targetId);
  }
  return QStringLiteral(
             "module(\n"
             "    name = \"%1\",\n"
             "    version = \"0.1.0\",\n"
             ")\n"
             "\n"
             "bazel_dep(name = \"rules_cc\", version = \"0.1.1\")\n")
      .arg(targetId);
}

QString buildBazelBuildFile(ProjectTemplateId tmpl, const QString& targetId, const QString& srcRelPath) {
  if (tmpl == ProjectTemplateId::RustCargo) {
    return QStringLiteral(
               "# Minimal Rust starter BUILD.bazel (uses local rustc or rules_rust when configured).\n"
               "genrule(\n"
               "    name = \"%1\",\n"
               "    srcs = [\"%2\"],\n"
               "    outs = [\"%1\"],\n"
               "    cmd = \"rustc -g $(location %2) -o $@\",\n"
               "    executable = True,\n"
               ")\n")
        .arg(targetId, srcRelPath);
  }
  if (tmpl == ProjectTemplateId::FortranFpm) {
    return QStringLiteral(
               "genrule(\n"
               "    name = \"%1\",\n"
               "    srcs = [\"src/%1.f90\", \"%2\"],\n"
               "    outs = [\"%1\"],\n"
               "    cmd = \"gfortran -g -O0 $(location src/%1.f90) $(location %2) -o $@\",\n"
               "    executable = True,\n"
               ")\n")
        .arg(targetId, srcRelPath);
  }
  QString copts;
  if (tmpl == ProjectTemplateId::MpiC) {
    copts = QStringLiteral("\"-std=c17\", \"-g\", \"-O0\", \"-Wall\", \"-Wextra\"");
  } else if (tmpl == ProjectTemplateId::MpiOpenMpCpp) {
    copts = QStringLiteral("\"-std=c++23\", \"-fopenmp\", \"-g\", \"-O0\", \"-Wall\", \"-Wextra\"");
  } else {
    copts = QStringLiteral("\"-std=c++23\", \"-g\", \"-O0\", \"-Wall\", \"-Wextra\"");
  }
  const QString linkopts =
      (tmpl == ProjectTemplateId::MpiOpenMpCpp)
          ? QStringLiteral("    linkopts = [\"-fopenmp\", \"-lmpi\"],\n")
          : ((tmpl == ProjectTemplateId::MpiCpp || tmpl == ProjectTemplateId::MpiC)
                 ? QStringLiteral("    linkopts = [\"-lmpi\"],\n")
                 : QString());
  return QStringLiteral(
             "load(\"@rules_cc//cc:defs.bzl\", \"cc_binary\")\n"
             "\n"
             "cc_binary(\n"
             "    name = \"%1\",\n"
             "    srcs = [\"%2\"],\n"
             "    copts = [%3],\n"
             "%4)\n")
      .arg(targetId, srcRelPath, copts, linkopts);
}

QString buildNinjaFile(ProjectTemplateId tmpl, const QString& targetId, const QString& srcRelPath) {
  if (tmpl == ProjectTemplateId::FortranFpm) {
    return QStringLiteral(
               "fc = gfortran\n"
               "fflags = -g -O0 -Wall -Wextra\n"
               "\n"
               "rule link_fortran\n"
               "  command = mkdir -p build && $fc $fflags -Jbuild $in -o $out\n"
               "  description = FC $out\n"
               "\n"
               "build build/%1: link_fortran src/%1.f90 %2\n"
               "default build/%1\n")
        .arg(targetId, srcRelPath);
  }
  if (tmpl == ProjectTemplateId::MpiFortran) {
    return QStringLiteral(
               "fc = mpifort\n"
               "fflags = -g -O0 -Wall -Wextra\n"
               "\n"
               "rule build_fortran\n"
               "  command = mkdir -p build && $fc $fflags $in -o $out\n"
               "  description = MPIFORT $out\n"
               "\n"
               "build build/%1: build_fortran %2\n"
               "default build/%1\n")
        .arg(targetId, srcRelPath);
  }
  if (tmpl == ProjectTemplateId::AsmX86_64 || tmpl == ProjectTemplateId::AsmArm64) {
    const QString cc = (tmpl == ProjectTemplateId::AsmArm64) ? QStringLiteral("gcc") : QStringLiteral("gcc");
    return QStringLiteral(
               "cc = %3\n"
               "asflags = -g -no-pie\n"
               "\n"
               "rule assemble\n"
               "  command = mkdir -p build && $cc $asflags $in -o $out\n"
               "  description = ASM $out\n"
               "\n"
               "build build/%1: assemble %2\n"
               "default build/%1\n")
        .arg(targetId, srcRelPath, cc);
  }
  if (tmpl == ProjectTemplateId::MpiC) {
    return QStringLiteral(
               "cc = mpicc\n"
               "cflags = -std=c17 -g -O0 -Wall -Wextra\n"
               "\n"
               "rule build_c\n"
               "  command = mkdir -p build && $cc $cflags $in -o $out\n"
               "  description = MPICC $out\n"
               "\n"
               "build build/%1: build_c %2\n"
               "default build/%1\n")
        .arg(targetId, srcRelPath);
  }
  const QString cxx = (tmpl == ProjectTemplateId::Cpp23) ? QStringLiteral("g++") : QStringLiteral("mpicxx");
  const QString ompFlag = (tmpl == ProjectTemplateId::MpiOpenMpCpp) ? QStringLiteral(" -fopenmp") : QString();
  return QStringLiteral(
             "cxx = %3\n"
             "cxxflags = -std=c++23%4 -g -O0 -Wall -Wextra\n"
             "\n"
             "rule build_cxx\n"
             "  command = mkdir -p build && $cxx $cxxflags $in -o $out\n"
             "  description = CXX $out\n"
             "\n"
             "build build/%1: build_cxx %2\n"
             "default build/%1\n")
      .arg(targetId, srcRelPath, cxx, ompFlag);
}

QString buildXmakeFile(ProjectTemplateId tmpl, const QString& targetId, const QString& srcRelPath) {
  QString lang = QStringLiteral("c++23");
  QString extra;
  if (tmpl == ProjectTemplateId::MpiC) {
    lang = QStringLiteral("c17");
    extra = QStringLiteral("    set_toolchains(\"gcc\")\n    add_cxflags(\"-g\", \"-O0\", \"-Wall\", \"-Wextra\")\n    add_syslinks(\"mpi\")\n");
  } else if (tmpl == ProjectTemplateId::MpiCpp) {
    extra = QStringLiteral("    add_cxxflags(\"-g\", \"-O0\", \"-Wall\", \"-Wextra\")\n    add_syslinks(\"mpi\")\n");
  } else if (tmpl == ProjectTemplateId::MpiOpenMpCpp) {
    extra = QStringLiteral("    add_cxxflags(\"-g\", \"-O0\", \"-fopenmp\", \"-Wall\", \"-Wextra\")\n    add_ldflags(\"-fopenmp\")\n    add_syslinks(\"mpi\")\n");
  } else {
    extra = QStringLiteral("    add_cxxflags(\"-g\", \"-O0\", \"-Wall\", \"-Wextra\")\n");
  }
  return QStringLiteral(
             "add_rules(\"mode.debug\", \"mode.release\")\n"
             "\n"
             "target(\"%1\")\n"
             "    set_kind(\"binary\")\n"
             "    set_languages(\"%3\")\n"
             "    set_targetdir(\"build\")\n"
             "    add_files(\"%2\")\n"
             "%4")
      .arg(targetId, srcRelPath, lang, extra);
}

QString buildFpmToml(const QString& targetId) {
  return QStringLiteral(
             "name = \"%1\"\n"
             "version = \"0.1.0\"\n"
             "license = \"MIT\"\n"
             "author = \"GridLock User\"\n"
             "\n"
             "[build]\n"
             "auto-executables = true\n"
             "auto-tests = true\n"
             "auto-examples = false\n"
             "\n"
             "[install]\n"
             "library = false\n"
             "\n"
             "[[executable]]\n"
             "name = \"%1\"\n"
             "source-dir = \"app\"\n"
             "main = \"main.f90\"\n")
      .arg(targetId);
}

QList<ScaffoldedFilePreview> buildAutotoolsFiles(ProjectTemplateId tmpl,
                                                 const QString& targetId,
                                                 const QString& srcRelPath) {
  QString configureAc;
  QString makefileAm;
  if (tmpl == ProjectTemplateId::MpiC) {
    configureAc = QStringLiteral(
                      "AC_INIT([%1], [0.1.0])\n"
                      "AM_INIT_AUTOMAKE([foreign subdir-objects -Wall])\n"
                      "AC_PROG_CC([mpicc gcc cc])\n"
                      "AC_CONFIG_FILES([Makefile])\n"
                      "AC_OUTPUT\n")
                      .arg(targetId);
    makefileAm = QStringLiteral(
                     "bin_PROGRAMS = %1\n"
                     "%1_SOURCES = %2\n"
                     "AM_CFLAGS = -std=c17 -g -O0 -Wall -Wextra\n")
                     .arg(targetId, srcRelPath);
  } else if (tmpl == ProjectTemplateId::MpiFortran || tmpl == ProjectTemplateId::FortranFpm) {
    const QString fcPref = (tmpl == ProjectTemplateId::MpiFortran) ? QStringLiteral("mpifort gfortran")
                                                                   : QStringLiteral("gfortran ifx flang");
    const QString srcs = (tmpl == ProjectTemplateId::FortranFpm)
                             ? QStringLiteral("src/%1.f90 %2").arg(targetId, srcRelPath)
                             : srcRelPath;
    configureAc = QStringLiteral(
                      "AC_INIT([%1], [0.1.0])\n"
                      "AM_INIT_AUTOMAKE([foreign subdir-objects -Wall])\n"
                      "AC_PROG_FC([%2])\n"
                      "AC_CONFIG_FILES([Makefile])\n"
                      "AC_OUTPUT\n")
                      .arg(targetId, fcPref);
    makefileAm = QStringLiteral(
                     "bin_PROGRAMS = %1\n"
                     "%1_SOURCES = %2\n"
                     "AM_FCFLAGS = -g -O0 -Wall -Wextra\n")
                     .arg(targetId, srcs);
  } else {
    const QString cxxPref = (tmpl == ProjectTemplateId::Cpp23) ? QStringLiteral("g++ clang++ c++")
                                                               : QStringLiteral("mpicxx mpic++ g++");
    const QString ompFlag = (tmpl == ProjectTemplateId::MpiOpenMpCpp) ? QStringLiteral(" -fopenmp") : QString();
    configureAc = QStringLiteral(
                      "AC_INIT([%1], [0.1.0])\n"
                      "AM_INIT_AUTOMAKE([foreign subdir-objects -Wall])\n"
                      "AC_PROG_CXX([%2])\n"
                      "AC_CONFIG_FILES([Makefile])\n"
                      "AC_OUTPUT\n")
                      .arg(targetId, cxxPref);
    makefileAm = QStringLiteral(
                     "bin_PROGRAMS = %1\n"
                     "%1_SOURCES = %2\n"
                     "AM_CXXFLAGS = -std=c++23%3 -g -O0 -Wall -Wextra\n")
                     .arg(targetId, srcRelPath, ompFlag);
  }
  return {
      {QStringLiteral("configure.ac"), configureAc, false},
      {QStringLiteral("Makefile.am"), makefileAm, false},
  };
}

QString buildCargoToml(const QString& targetId) {
  return QStringLiteral(
             "[package]\n"
             "name = \"%1\"\n"
             "version = \"0.1.0\"\n"
             "edition = \"2021\"\n"
             "\n"
             "[profile.dev]\n"
             "debug = true\n"
             "opt-level = 0\n")
      .arg(targetId);
}

QString buildOlsJson() {
  return QStringLiteral(
      "{\n"
      "  \"$schema\": \"https://raw.githubusercontent.com/DanielGavin/ols/master/misc/ols.schema.json\",\n"
      "  \"collections\": [],\n"
      "  \"enable_semantic_tokens\": true,\n"
      "  \"enable_document_symbols\": true,\n"
      "  \"enable_hover\": true,\n"
      "  \"enable_snippets\": true\n"
      "}\n");
}

QString buildZigBuildScript(const QString& targetId) {
  return QStringLiteral(
             "const std = @import(\"std\");\n"
             "\n"
             "pub fn build(b: *std.Build) void {\n"
             "    const target = b.standardTargetOptions(.{});\n"
             "    const optimize = b.standardOptimizeOption(.{});\n"
             "\n"
             "    const root_module = b.createModule(.{\n"
             "        .root_source_file = b.path(\"src/main.zig\"),\n"
             "        .target = target,\n"
             "        .optimize = optimize,\n"
             "    });\n"
             "\n"
             "    const exe = b.addExecutable(.{\n"
             "        .name = \"%1\",\n"
             "        .root_module = root_module,\n"
             "    });\n"
             "    b.installArtifact(exe);\n"
             "\n"
             "    const exe_tests = b.addTest(.{\n"
             "        .root_module = root_module,\n"
             "    });\n"
             "    const run_exe_tests = b.addRunArtifact(exe_tests);\n"
             "    const test_step = b.step(\"test\", \"Run unit tests\");\n"
             "    test_step.dependOn(&run_exe_tests.step);\n"
             "}\n")
      .arg(targetId);
}

QString buildZigZon(const QString& targetId) {
  return QStringLiteral(
             ".{\n"
             "    .name = .%1,\n"
             "    .version = \"0.1.0\",\n"
             "    // Run `zig build` once if Zig requests pinning a generated .fingerprint.\n"
             "    .minimum_zig_version = \"0.14.0\",\n"
             "    .dependencies = .{},\n"
             "    .paths = .{\n"
             "        \"build.zig\",\n"
             "        \"build.zig.zon\",\n"
             "        \"src\",\n"
             "    },\n"
             "}\n")
      .arg(targetId);
}

QString buildGenericBuildScript(ProjectTemplateId tmpl, const QString& targetId, const QString& srcRelPath) {
  QString compileCmd;
  if (tmpl == ProjectTemplateId::MpiC) {
    compileCmd = QStringLiteral("mpicc -std=c17 -g -O0 -Wall -Wextra \"%1\" -o \"build/%2\"").arg(srcRelPath, targetId);
  } else if (tmpl == ProjectTemplateId::MpiCpp) {
    compileCmd = QStringLiteral("mpicxx -std=c++23 -g -O0 -Wall -Wextra \"%1\" -o \"build/%2\"").arg(srcRelPath, targetId);
  } else if (tmpl == ProjectTemplateId::MpiOpenMpCpp) {
    compileCmd = QStringLiteral("mpicxx -std=c++23 -fopenmp -g -O0 -Wall -Wextra \"%1\" -o \"build/%2\"").arg(srcRelPath, targetId);
  } else if (tmpl == ProjectTemplateId::MpiFortran) {
    compileCmd = QStringLiteral("mpifort -g -O0 -Wall -Wextra \"%1\" -o \"build/%2\"").arg(srcRelPath, targetId);
  } else if (tmpl == ProjectTemplateId::FortranFpm) {
    compileCmd = QStringLiteral("gfortran -g -O0 -Wall -Wextra -Jbuild \"src/%2.f90\" \"%1\" -o \"build/%2\"").arg(srcRelPath, targetId);
  } else if (tmpl == ProjectTemplateId::RustCargo) {
    compileCmd = QStringLiteral("rustc -g \"%1\" -o \"build/%2\"").arg(srcRelPath, targetId);
  } else if (tmpl == ProjectTemplateId::OdinApp) {
    compileCmd = QStringLiteral("odin build src -debug -o:none -out:\"build/%1\"").arg(targetId);
  } else if (tmpl == ProjectTemplateId::ZigApp) {
    compileCmd = QStringLiteral("zig build-exe \"%1\" -O Debug -femit-bin=\"build/%2\"").arg(srcRelPath, targetId);
  } else if (tmpl == ProjectTemplateId::AsmX86_64 || tmpl == ProjectTemplateId::AsmArm64) {
    compileCmd = QStringLiteral("gcc -g -no-pie \"%1\" -o \"build/%2\"").arg(srcRelPath, targetId);
  } else {
    compileCmd = QStringLiteral("g++ -std=c++23 -g -O0 -Wall -Wextra \"%1\" -o \"build/%2\"").arg(srcRelPath, targetId);
  }
  return QStringLiteral(
             "#!/usr/bin/env bash\n"
             "set -euo pipefail\n"
             "\n"
             "case \"${1:-build}\" in\n"
             "  clean)\n"
             "    rm -rf build\n"
             "    ;;\n"
             "  test)\n"
             "    mkdir -p build\n"
             "    %1\n"
             "    \"./build/%2\"\n"
             "    ;;\n"
             "  build|*)\n"
             "    mkdir -p build\n"
             "    %1\n"
             "    ;;\n"
             "esac\n")
      .arg(compileCmd, targetId);
}

QString buildGenericWorkspaceTomlSnippet(const QString& /*targetId*/) {
  return QStringLiteral(
      "# Explicit opt-in [build.generic] configuration (argv-only; requires trusting workspace).\n"
      "[build.generic]\n"
      "program = \"scripts/build.sh\"\n"
      "build_args = [\"build\"]\n"
      "clean_args = [\"clean\"]\n"
      "test_args = [\"test\"]\n"
      "output_dirs = [\"build\"]\n");
}

}  // namespace

QList<ScaffoldedFilePreview> buildTemplateSourceFiles(ProjectTemplateId tmpl,
                                                      BuildSystemKind buildSystem,
                                                      const QString& targetId) {
  switch (tmpl) {
    case ProjectTemplateId::Cpp23:
      return {{QStringLiteral("src/main.cpp"), buildCpp23Source(targetId), false}};
    case ProjectTemplateId::FortranFpm: {
      QList<ScaffoldedFilePreview> files;
      files.append({QStringLiteral("app/main.f90"), buildFortranFpmMain(targetId), false});
      files.append({QStringLiteral("src/%1.f90").arg(targetId), buildFortranFpmModule(targetId), false});
      if (buildSystem == BuildSystemKind::Fpm) {
        files.append({QStringLiteral("test/check.f90"), buildFortranFpmTest(targetId), false});
      }
      return files;
    }
    case ProjectTemplateId::RustCargo:
      return {{QStringLiteral("src/main.rs"), buildRustSource(targetId), false}};
    case ProjectTemplateId::OdinApp:
      return {{QStringLiteral("src/main.odin"), buildOdinSource(targetId), false}};
    case ProjectTemplateId::ZigApp:
      return {{QStringLiteral("src/main.zig"), buildZigSource(targetId), false}};
    default:
      return {{primarySourceRelativePath(tmpl), buildStarterSource(tmpl, targetId), false}};
  }
}

QList<ScaffoldedFilePreview> buildExtendedBuildSystemFiles(ProjectTemplateId tmpl,
                                                           BuildSystemKind buildSystem,
                                                           const QString& targetId,
                                                           const QString& srcRelPath) {
  switch (buildSystem) {
    case BuildSystemKind::Bazel:
      return {
          {QStringLiteral("MODULE.bazel"), buildBazelModule(tmpl, targetId), false},
          {QStringLiteral("BUILD.bazel"), buildBazelBuildFile(tmpl, targetId, srcRelPath), false},
          {QStringLiteral(".bazelrc"), QStringLiteral("build --compilation_mode=dbg\n"), false},
      };
    case BuildSystemKind::Ninja:
      return {{QStringLiteral("build.ninja"), buildNinjaFile(tmpl, targetId, srcRelPath), false}};
    case BuildSystemKind::Xmake:
      return {{QStringLiteral("xmake.lua"), buildXmakeFile(tmpl, targetId, srcRelPath), false}};
    case BuildSystemKind::Fpm:
      return {{QStringLiteral("fpm.toml"), buildFpmToml(targetId), false}};
    case BuildSystemKind::Autotools:
      return buildAutotoolsFiles(tmpl, targetId, srcRelPath);
    case BuildSystemKind::Cargo:
      return {{QStringLiteral("Cargo.toml"), buildCargoToml(targetId), false}};
    case BuildSystemKind::Odin:
      return {{QStringLiteral("ols.json"), buildOlsJson(), false}};
    case BuildSystemKind::Zig:
      return {
          {QStringLiteral("build.zig"), buildZigBuildScript(targetId), false},
          {QStringLiteral("build.zig.zon"), buildZigZon(targetId), false},
      };
    case BuildSystemKind::GenericScript:
      return {
          {QStringLiteral("scripts/build.sh"), buildGenericBuildScript(tmpl, targetId, srcRelPath), true},
          {QStringLiteral(".gridlock/workspace.toml"), buildGenericWorkspaceTomlSnippet(targetId), false},
      };
    case BuildSystemKind::CMake:
    case BuildSystemKind::Meson:
    case BuildSystemKind::Make:
    case BuildSystemKind::SingleFile:
      break;
  }
  return {};
}

QString buildSpackEnvironment(ProjectTemplateId tmpl, const QString& targetId) {
  QStringList specs;
  if (ProjectScaffolder::templateUsesMpi(tmpl)) {
    specs << QStringLiteral("openmpi");
  }
  if (tmpl == ProjectTemplateId::MpiFortran || tmpl == ProjectTemplateId::FortranFpm) {
    specs << QStringLiteral("gcc");
  } else if (tmpl == ProjectTemplateId::RustCargo) {
    specs << QStringLiteral("rust");
  } else if (tmpl == ProjectTemplateId::ZigApp) {
    specs << QStringLiteral("zig");
  } else {
    specs << QStringLiteral("cmake") << QStringLiteral("ninja");
  }
  QString specLines;
  for (const QString& s : specs) {
    specLines += QStringLiteral("    - %1\n").arg(s);
  }
  return QStringLiteral(
             "# Spack environment manifest for %1\n"
             "spack:\n"
             "  specs:\n"
             "%2"
             "  view: true\n"
             "  concretizer:\n"
             "    unify: true\n")
      .arg(targetId, specLines);
}

}  // namespace gridlock::core::detail
