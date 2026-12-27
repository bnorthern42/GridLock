/**
 * @file CudaHipSyntaxOverlay.cpp
 * @brief Lightweight CUDA (`.cu`, `.cuh`) and HIP (`.hip`) syntax overlays layered on top of
 *        GridLock's base C++ `LexerLanguageSpec` without duplicating the C++ lexer.
 */

#include "CudaHipSyntaxOverlay.hpp"

#include <initializer_list>
#include <string>

namespace gridlock::services::editor::detail {

namespace {

void appendWords(std::vector<std::string>& dst, std::initializer_list<const char*> words) {
  dst.reserve(dst.size() + words.size());
  for (const char* w : words) dst.emplace_back(w);
}

void applySharedGpuOverlay(LexerLanguageSpec& s) {
  s.cudaLaunchChevrons = true;
  appendWords(s.keywords, {
      "__global__",
      "__device__",
      "__host__",
      "__shared__",
      "__constant__",
      "__managed__",
      "__restrict__",
      "__forceinline__",
      "__noinline__",
      "__launch_bounds__",
  });
  appendWords(s.types, {"dim3"});
  appendWords(s.registers, {
      "threadIdx",
      "blockIdx",
      "blockDim",
      "gridDim",
      "warpSize",
  });
  appendWords(s.directives, {"__CUDA_ARCH__"});
  appendWords(s.functions, {
      "__syncthreads",
      "__threadfence_system",
  });
}

}  // namespace

LexerLanguageSpec makeCudaOverlaySpec(const LexerLanguageSpec& baseCppSpec) {
  LexerLanguageSpec s = baseCppSpec;
  s.languageId = QStringLiteral("cuda");
  s.displayName = QStringLiteral("CUDA");
  s.aliases = {QStringLiteral("cuda"), QStringLiteral("cu"), QStringLiteral("cuh")};
  s.extensions = {QStringLiteral(".cu"), QStringLiteral(".cuh")};
  s.editorLanguage = EditorLanguage::Cuda;
  applySharedGpuOverlay(s);
  appendWords(s.keywords, {
      "__grid_constant__",
      "__inline_hint__",
      "__tile__",
      "__tile_global__",
  });
  return s;
}

LexerLanguageSpec makeHipOverlaySpec(const LexerLanguageSpec& baseCppSpec) {
  LexerLanguageSpec s = baseCppSpec;
  s.languageId = QStringLiteral("hip");
  s.displayName = QStringLiteral("HIP");
  s.aliases = {QStringLiteral("hip"), QStringLiteral("rocm")};
  s.extensions = {QStringLiteral(".hip")};
  s.editorLanguage = EditorLanguage::Hip;
  applySharedGpuOverlay(s);
  appendWords(s.directives, {
      "HIP_KERNEL_NAME",
      "__HIP_DEVICE_COMPILE__",
  });
  appendWords(s.functions, {"hipLaunchKernelGGL"});
  return s;
}

}  // namespace gridlock::services::editor::detail
