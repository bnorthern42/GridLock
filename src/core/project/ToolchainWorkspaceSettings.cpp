/**
 * @file ToolchainWorkspaceSettings.cpp
 * @brief Atomic `.gridlock/settings.toml` `[toolchain_build]` persistence for `ToolchainProjectDetector`.
 */

#include "ToolchainProjectDetector.hpp"

#include <QDir>
#include <QFileInfo>
#include <QSaveFile>

#include <sstream>
#include <toml++/toml.hpp>

namespace gridlock::core {

ToolchainWorkspaceSettings ToolchainProjectDetector::loadWorkspaceSettings(const QString& workspaceRoot) {
  ToolchainWorkspaceSettings s;
  const QString root = workspaceRoot.trimmed();
  if (root.isEmpty()) return s;
  const QString settingsFile = QDir(root).filePath(QStringLiteral(".gridlock/settings.toml"));
  if (!QFileInfo::exists(settingsFile)) return s;

  try {
    const toml::table tbl = toml::parse_file(settingsFile.toStdString());
    if (const auto* pb = tbl["toolchain_build"].as_table()) {
      s.buildSystemOverride = QString::fromStdString((*pb)["build_system_override"].value_or("auto"));
      s.rustToolchain = QString::fromStdString((*pb)["rust_toolchain"].value_or(""));
      s.cargoPackage = QString::fromStdString((*pb)["cargo_package"].value_or(""));
      s.cargoBin = QString::fromStdString((*pb)["cargo_bin"].value_or(""));
      s.cargoProfile = QString::fromStdString((*pb)["cargo_profile"].value_or("dev"));
      s.cargoFeatures = QString::fromStdString((*pb)["cargo_features"].value_or(""));
      s.cargoNoDefaultFeatures = (*pb)["cargo_no_default_features"].value_or(false);
      s.cargoTargetTriple = QString::fromStdString((*pb)["cargo_target_triple"].value_or(""));
      s.cargoExtraArgs = QString::fromStdString((*pb)["cargo_extra_args"].value_or(""));
      s.rustGdbPath = QString::fromStdString((*pb)["rust_gdb_path"].value_or(""));
      s.rustLldbPath = QString::fromStdString((*pb)["rust_lldb_path"].value_or(""));

      s.odinPath = QString::fromStdString((*pb)["odin_path"].value_or(""));
      s.odinSingleFileMode = (*pb)["odin_single_file_mode"].value_or(false);
      s.odinSingleFile = QString::fromStdString((*pb)["odin_single_file"].value_or(""));
      s.odinDebugPreset = (*pb)["odin_debug_preset"].value_or(true);
      s.odinOptMode = QString::fromStdString((*pb)["odin_opt_mode"].value_or("none"));
      s.odinBuildMode = QString::fromStdString((*pb)["odin_build_mode"].value_or("exe"));
      s.odinExtraCollections = QString::fromStdString((*pb)["odin_extra_collections"].value_or(""));
      s.odinVet = (*pb)["odin_vet"].value_or(false);
      s.odinStrictStyle = (*pb)["odin_strict_style"].value_or(false);
      s.odinJsonErrors = (*pb)["odin_json_errors"].value_or(true);
      s.odinKeepTestExecutable = (*pb)["odin_keep_test_executable"].value_or(true);
      s.odinExtraArgs = QString::fromStdString((*pb)["odin_extra_args"].value_or(""));

      s.zigPath = QString::fromStdString((*pb)["zig_path"].value_or(""));
      s.zigStep = QString::fromStdString((*pb)["zig_step"].value_or("install"));
      s.zigOptimize = QString::fromStdString((*pb)["zig_optimize"].value_or("Debug"));
      s.zigTargetTriple = QString::fromStdString((*pb)["zig_target_triple"].value_or(""));
      s.zigExtraArgs = QString::fromStdString((*pb)["zig_extra_args"].value_or(""));

      s.outputBinaryOverride = QString::fromStdString((*pb)["output_binary_override"].value_or(""));
    }
  } catch (...) {
  }
  return s;
}

bool ToolchainProjectDetector::saveWorkspaceSettings(const QString& workspaceRoot,
                                                  const ToolchainWorkspaceSettings& s) {
  const QString root = workspaceRoot.trimmed();
  if (root.isEmpty()) return false;
  QDir dir(root);
  if (!dir.mkpath(QStringLiteral(".gridlock"))) return false;
  const QString settingsFile = dir.filePath(QStringLiteral(".gridlock/settings.toml"));

  toml::table tbl;
  if (QFileInfo::exists(settingsFile)) {
    try {
      tbl = toml::parse_file(settingsFile.toStdString());
    } catch (...) {
      return false;
    }
  }

  toml::table pb;
  pb.insert_or_assign("build_system_override",
                      (s.buildSystemOverride.trimmed().isEmpty() ? QStringLiteral("auto")
                                                                 : s.buildSystemOverride.trimmed())
                          .toStdString());
  pb.insert_or_assign("rust_toolchain", s.rustToolchain.trimmed().toStdString());
  pb.insert_or_assign("cargo_package", s.cargoPackage.trimmed().toStdString());
  pb.insert_or_assign("cargo_bin", s.cargoBin.trimmed().toStdString());
  pb.insert_or_assign("cargo_profile",
                      (s.cargoProfile.trimmed().isEmpty() ? QStringLiteral("dev") : s.cargoProfile.trimmed())
                          .toStdString());
  pb.insert_or_assign("cargo_features", s.cargoFeatures.trimmed().toStdString());
  pb.insert_or_assign("cargo_no_default_features", s.cargoNoDefaultFeatures);
  pb.insert_or_assign("cargo_target_triple", s.cargoTargetTriple.trimmed().toStdString());
  pb.insert_or_assign("cargo_extra_args", s.cargoExtraArgs.trimmed().toStdString());
  pb.insert_or_assign("rust_gdb_path", s.rustGdbPath.trimmed().toStdString());
  pb.insert_or_assign("rust_lldb_path", s.rustLldbPath.trimmed().toStdString());

  pb.insert_or_assign("odin_path", s.odinPath.trimmed().toStdString());
  pb.insert_or_assign("odin_single_file_mode", s.odinSingleFileMode);
  pb.insert_or_assign("odin_single_file", s.odinSingleFile.trimmed().toStdString());
  pb.insert_or_assign("odin_debug_preset", s.odinDebugPreset);
  pb.insert_or_assign("odin_opt_mode",
                      (s.odinOptMode.trimmed().isEmpty() ? QStringLiteral("none") : s.odinOptMode.trimmed())
                          .toStdString());
  pb.insert_or_assign("odin_build_mode",
                      (s.odinBuildMode.trimmed().isEmpty() ? QStringLiteral("exe") : s.odinBuildMode.trimmed())
                          .toStdString());
  pb.insert_or_assign("odin_extra_collections", s.odinExtraCollections.trimmed().toStdString());
  pb.insert_or_assign("odin_vet", s.odinVet);
  pb.insert_or_assign("odin_strict_style", s.odinStrictStyle);
  pb.insert_or_assign("odin_json_errors", s.odinJsonErrors);
  pb.insert_or_assign("odin_keep_test_executable", s.odinKeepTestExecutable);
  pb.insert_or_assign("odin_extra_args", s.odinExtraArgs.trimmed().toStdString());

  pb.insert_or_assign("zig_path", s.zigPath.trimmed().toStdString());
  pb.insert_or_assign("zig_step",
                      (s.zigStep.trimmed().isEmpty() ? QStringLiteral("install") : s.zigStep.trimmed()).toStdString());
  pb.insert_or_assign("zig_optimize",
                      (s.zigOptimize.trimmed().isEmpty() ? QStringLiteral("Debug") : s.zigOptimize.trimmed())
                          .toStdString());
  pb.insert_or_assign("zig_target_triple", s.zigTargetTriple.trimmed().toStdString());
  pb.insert_or_assign("zig_extra_args", s.zigExtraArgs.trimmed().toStdString());

  pb.insert_or_assign("output_binary_override", s.outputBinaryOverride.trimmed().toStdString());
  tbl.insert_or_assign("toolchain_build", std::move(pb));

  std::ostringstream oss;
  oss << tbl << '\n';
  const std::string outBytes = oss.str();

  QSaveFile out(settingsFile);
  if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) return false;
  if (out.write(outBytes.data(), static_cast<qint64>(outBytes.size())) != static_cast<qint64>(outBytes.size())) {
    out.cancelWriting();
    return false;
  }
  return out.commit();
}

}  // namespace gridlock::core
