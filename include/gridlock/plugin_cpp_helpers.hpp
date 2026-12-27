/**
 * @file plugin_cpp_helpers.hpp
 * @brief Header-only C++23 convenience wrappers over GridLock's C99 Plugin ABI v2.x (v2.1 / v2.2).
 *
 * Strictly layers on top of pure-C99 `<gridlock/plugin_api.h>` with zero Qt6 or internal
 * GridLock dependencies. No STL types cross the `extern "C"` ABI boundary; all callbacks
 * stay exception-safe via `gridlock::plugin::catchToStatus(...)`.
 */

#ifndef GRIDLOCK_PLUGIN_CPP_HELPERS_HPP
#define GRIDLOCK_PLUGIN_CPP_HELPERS_HPP

#include "plugin_api.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <memory>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace gridlock::plugin {

/// @brief Packed C99 Plugin ABI v2.2 version constant (`0x00020002u`).
inline constexpr uint32_t kAbiVersion = GRIDLOCK_PLUGIN_API_VERSION;
/// @brief Expected ABI major version (`2u`).
inline constexpr uint32_t kAbiMajor = GRIDLOCK_PLUGIN_ABI_MAJOR;
/// @brief Expected ABI minor version (`2u`).
inline constexpr uint32_t kAbiMinor = GRIDLOCK_PLUGIN_ABI_MINOR;

namespace detail {

[[nodiscard]] inline bool hasEmbeddedNul(std::string_view sv) noexcept {
  return sv.find('\0') != std::string_view::npos;
}

template <typename FetchFn>
[[nodiscard]] inline std::expected<std::string, GridLockStatus> fetchUtf8String(
    FetchFn&& fetch, size_t initialCap = 256u) {
  std::string buf(initialCap, '\0');
  size_t required = 0u;
  GridLockStatus st = fetch(buf.data(), buf.size(), &required);
  if (st == GRIDLOCK_ERR_BUFFER_TOO_SMALL && required > 0u) {
    buf.assign(required + 1u, '\0');
    st = fetch(buf.data(), buf.size(), &required);
  }
  if (st != GRIDLOCK_OK) return std::unexpected(st);
  buf.resize(required);
  return buf;
}

}  // namespace detail

/// @brief Validates that `host` matches ABI major version `2` and has required sub-tables.
[[nodiscard]] inline GridLockStatus validateHostAbi(const gridlock_host_api_t* host) noexcept {
  if (host == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
  if (GRIDLOCK_API_VERSION_MAJOR(host->api_version) != kAbiMajor ||
      host->struct_size < static_cast<uint32_t>(sizeof(gridlock_host_api_t))) {
    return GRIDLOCK_ERR_ABI_MISMATCH;
  }
  if (host->core == nullptr || host->dbg == nullptr) {
    return GRIDLOCK_ERR_ABI_MISMATCH;
  }
  return GRIDLOCK_OK;
}

/// @brief Validates and initializes the ABI v2.1 header fields of `outDesc`.
[[nodiscard]] inline GridLockStatus initPluginDescriptorHeader(
    gridlock_plugin_descriptor_t* outDesc) noexcept {
  if (outDesc == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
  if (outDesc->struct_size != 0u &&
      outDesc->struct_size < static_cast<uint32_t>(sizeof(gridlock_plugin_descriptor_t))) {
    return GRIDLOCK_ERR_ABI_MISMATCH;
  }
  std::memset(outDesc, 0, sizeof(gridlock_plugin_descriptor_t));
  outDesc->api_version = kAbiVersion;
  outDesc->struct_size = static_cast<uint32_t>(sizeof(gridlock_plugin_descriptor_t));
  return GRIDLOCK_OK;
}

/// @brief Exception firewall ensuring C++ exceptions never unwind across `extern "C"` frames.
template <typename Fn>
[[nodiscard]] inline GridLockStatus catchToStatus(Fn&& fn) noexcept {
  try {
    return static_cast<GridLockStatus>(std::forward<Fn>(fn)());
  } catch (const std::bad_alloc&) {
    return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

/// @brief Allocates and constructs `T` using the host's tracked allocator (`core->alloc_bytes`).
template <typename T, typename... Args>
[[nodiscard]] inline T* hostNew(const gridlock_host_api_t* host, Args&&... args) noexcept {
  if (host == nullptr || host->core == nullptr || host->core->alloc_bytes == nullptr) {
    return nullptr;
  }
  void* mem = host->core->alloc_bytes(host->host_ctx, sizeof(T));
  if (mem == nullptr) return nullptr;
  try {
    return ::new (mem) T(std::forward<Args>(args)...);
  } catch (...) {
    if (host->core->free_bytes != nullptr) host->core->free_bytes(host->host_ctx, mem);
    return nullptr;
  }
}

/// @brief Destroys `ptr` and returns its memory via the host allocator (`core->free_bytes`).
template <typename T>
inline void hostDelete(const gridlock_host_api_t* host, T* ptr) noexcept {
  if (ptr == nullptr) return;
  ptr->~T();
  if (host != nullptr && host->core != nullptr && host->core->free_bytes != nullptr) {
    host->core->free_bytes(host->host_ctx, ptr);
  }
}

/// @brief Writes a log entry via `host->core->log_message`.
inline GridLockStatus logMessage(const gridlock_host_api_t* host,
                                 GridLockLogLevel level,
                                 std::string_view message) noexcept {
  if (host == nullptr || host->core == nullptr || host->core->log_message == nullptr ||
      detail::hasEmbeddedNul(message)) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  try {
    const std::string owned(message);
    return host->core->log_message(host->host_ctx, level, owned.c_str());
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

/// @brief Queries GridLock's active configuration directory path (`core->get_config_dir`).
[[nodiscard]] inline std::expected<std::string, GridLockStatus> configDir(
    const gridlock_host_api_t* host) {
  if (host == nullptr || host->core == nullptr || host->core->get_config_dir == nullptr) {
    return std::unexpected(GRIDLOCK_ERR_UNSUPPORTED);
  }
  return detail::fetchUtf8String([&](char* out, size_t cap, size_t* len) {
    return host->core->get_config_dir(host->host_ctx, out, cap, len);
  });
}

/// @brief Queries GridLock's writable plugin data directory path (`core->get_data_dir`).
[[nodiscard]] inline std::expected<std::string, GridLockStatus> dataDir(
    const gridlock_host_api_t* host) {
  if (host == nullptr || host->core == nullptr || host->core->get_data_dir == nullptr) {
    return std::unexpected(GRIDLOCK_ERR_UNSUPPORTED);
  }
  return detail::fetchUtf8String([&](char* out, size_t cap, size_t* len) {
    return host->core->get_data_dir(host->host_ctx, out, cap, len);
  });
}

/// @brief Queries the active workspace root directory (`core->get_workspace_root`).
[[nodiscard]] inline std::expected<std::string, GridLockStatus> workspaceRoot(
    const gridlock_host_api_t* host) {
  if (host == nullptr || host->core == nullptr || host->core->get_workspace_root == nullptr) {
    return std::unexpected(GRIDLOCK_ERR_UNSUPPORTED);
  }
  return detail::fetchUtf8String([&](char* out, size_t cap, size_t* len) {
    return host->core->get_workspace_root(host->host_ctx, out, cap, len);
  });
}

/// @brief Queries whether the active workspace is trusted (`core->is_workspace_trusted`).
[[nodiscard]] inline std::expected<bool, GridLockStatus> isWorkspaceTrusted(
    const gridlock_host_api_t* host) noexcept {
  if (host == nullptr || host->core == nullptr || host->core->is_workspace_trusted == nullptr) {
    return std::unexpected(GRIDLOCK_ERR_UNSUPPORTED);
  }
  bool trusted = false;
  const GridLockStatus st = host->core->is_workspace_trusted(host->host_ctx, &trusted);
  if (st != GRIDLOCK_OK) return std::unexpected(st);
  return trusted;
}

/// @brief Returns the active focused 0-based MPI rank (`dbg->active_rank`).
[[nodiscard]] inline std::expected<int32_t, GridLockStatus> activeRank(
    const gridlock_host_api_t* host) noexcept {
  if (host == nullptr || host->dbg == nullptr || host->dbg->active_rank == nullptr) {
    return std::unexpected(GRIDLOCK_ERR_UNSUPPORTED);
  }
  int32_t rank = -1;
  const GridLockStatus st = host->dbg->active_rank(host->host_ctx, &rank);
  if (st != GRIDLOCK_OK) return std::unexpected(st);
  return rank;
}

/// @brief Returns the active session's MPI rank count (`dbg->rank_count`).
[[nodiscard]] inline std::expected<int32_t, GridLockStatus> rankCount(
    const gridlock_host_api_t* host) noexcept {
  if (host == nullptr || host->dbg == nullptr || host->dbg->rank_count == nullptr) {
    return std::unexpected(GRIDLOCK_ERR_UNSUPPORTED);
  }
  int32_t count = 0;
  const GridLockStatus st = host->dbg->rank_count(host->host_ctx, &count);
  if (st != GRIDLOCK_OK) return std::unexpected(st);
  return count;
}

/// @brief Evaluates debugger expression `expr` on stopped `rank` (`dbg->eval_expr`).
[[nodiscard]] inline std::expected<std::string, GridLockStatus> evalExpr(
    const gridlock_host_api_t* host, int32_t rank, std::string_view expr) {
  if (host == nullptr || host->dbg == nullptr || host->dbg->eval_expr == nullptr) {
    return std::unexpected(GRIDLOCK_ERR_UNSUPPORTED);
  }
  if (rank < 0 || expr.empty() || detail::hasEmbeddedNul(expr)) {
    return std::unexpected(GRIDLOCK_ERR_INVALID_ARG);
  }
  const std::string exprOwned(expr);
  return detail::fetchUtf8String([&](char* out, size_t cap, size_t* len) {
    return host->dbg->eval_expr(host->host_ctx, rank, exprOwned.c_str(), out, cap, len);
  });
}

/// @brief Reads raw bytes from stopped `rank` at `address` (`dbg->read_memory`).
[[nodiscard]] inline std::expected<size_t, GridLockStatus> readBytes(
    const gridlock_host_api_t* host,
    int32_t rank,
    uint64_t address,
    std::span<std::byte> out) noexcept {
  if (host == nullptr || host->dbg == nullptr || host->dbg->read_memory == nullptr) {
    return std::unexpected(GRIDLOCK_ERR_UNSUPPORTED);
  }
  if (rank < 0) return std::unexpected(GRIDLOCK_ERR_INVALID_ARG);
  size_t bytesRead = 0u;
  const GridLockStatus st = host->dbg->read_memory(
      host->host_ctx, rank, address, out.empty() ? nullptr : out.data(), out.size(), &bytesRead);
  if (st != GRIDLOCK_OK) return std::unexpected(st);
  return bytesRead;
}

/// @brief Writes raw bytes into stopped `rank` at `address` (`dbg->write_memory`).
[[nodiscard]] inline std::expected<size_t, GridLockStatus> writeBytes(
    const gridlock_host_api_t* host,
    int32_t rank,
    uint64_t address,
    std::span<const std::byte> data) noexcept {
  if (host == nullptr || host->dbg == nullptr || host->dbg->write_memory == nullptr) {
    return std::unexpected(GRIDLOCK_ERR_UNSUPPORTED);
  }
  if (rank < 0) return std::unexpected(GRIDLOCK_ERR_INVALID_ARG);
  size_t written = 0u;
  const GridLockStatus st = host->dbg->write_memory(
      host->host_ctx, rank, address, data.empty() ? nullptr : data.data(), data.size(), &written);
  if (st != GRIDLOCK_OK) return std::unexpected(st);
  return written;
}

/// @brief Reads a single trivially-copyable value `T` from stopped `rank` at `address`.
template <typename T>
  requires std::is_trivially_copyable_v<T>
[[nodiscard]] inline std::expected<T, GridLockStatus> readPod(
    const gridlock_host_api_t* host, int32_t rank, uint64_t address) noexcept {
  T value{};
  const auto res = readBytes(host, rank, address, std::as_writable_bytes(std::span<T, 1>(&value, 1)));
  if (!res.has_value()) return std::unexpected(res.error());
  if (*res != sizeof(T)) return std::unexpected(GRIDLOCK_ERR_MEMORY_READ_FAILED);
  return value;
}

/// @brief Queries static type metadata for `expr` on stopped `rank` (`dbg->query_type_info`).
[[nodiscard]] inline std::expected<GridLockTypeInfo, GridLockStatus> queryTypeInfo(
    const gridlock_host_api_t* host, int32_t rank, std::string_view expr) {
  if (host == nullptr || host->dbg == nullptr || host->dbg->query_type_info == nullptr) {
    return std::unexpected(GRIDLOCK_ERR_UNSUPPORTED);
  }
  if (rank < 0 || expr.empty() || detail::hasEmbeddedNul(expr)) {
    return std::unexpected(GRIDLOCK_ERR_INVALID_ARG);
  }
  GridLockTypeInfo info{};
  info.struct_size = static_cast<uint32_t>(sizeof(GridLockTypeInfo));
  const std::string exprOwned(expr);
  const GridLockStatus st = host->dbg->query_type_info(host->host_ctx, rank, exprOwned.c_str(), &info);
  if (st != GRIDLOCK_OK) return std::unexpected(st);
  return info;
}

/// @brief Resolves contiguous array/container range for `expr` (`dbg->resolve_contiguous_range`).
[[nodiscard]] inline std::expected<GridLockContiguousRange, GridLockStatus> resolveContiguousRange(
    const gridlock_host_api_t* host, int32_t rank, std::string_view expr) {
  if (host == nullptr || host->dbg == nullptr || host->dbg->resolve_contiguous_range == nullptr) {
    return std::unexpected(GRIDLOCK_ERR_UNSUPPORTED);
  }
  if (rank < 0 || expr.empty() || detail::hasEmbeddedNul(expr)) {
    return std::unexpected(GRIDLOCK_ERR_INVALID_ARG);
  }
  GridLockContiguousRange range{};
  range.struct_size = static_cast<uint32_t>(sizeof(GridLockContiguousRange));
  const std::string exprOwned(expr);
  const GridLockStatus st =
      host->dbg->resolve_contiguous_range(host->host_ctx, rank, exprOwned.c_str(), &range);
  if (st != GRIDLOCK_OK) return std::unexpected(st);
  return range;
}

/// @brief Registers a Variables dock context-menu action (`dbg->register_variable_action`).
[[nodiscard]] inline GridLockStatus registerVariableAction(
    const gridlock_host_api_t* host,
    std::string_view actionId,
    std::string_view menuLabel,
    std::string_view typeRegex,
    GridLockVariableActionCallback cb,
    void* pluginCtx) {
  if (host == nullptr || host->dbg == nullptr || host->dbg->register_variable_action == nullptr) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
  if (actionId.empty() || menuLabel.empty() || typeRegex.empty() || cb == nullptr ||
      detail::hasEmbeddedNul(actionId) || detail::hasEmbeddedNul(menuLabel) ||
      detail::hasEmbeddedNul(typeRegex)) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  const std::string id(actionId);
  const std::string label(menuLabel);
  const std::string regex(typeRegex);
  return host->dbg->register_variable_action(
      host->host_ctx, id.c_str(), label.c_str(), regex.c_str(), cb, pluginCtx);
}

/// @brief Queries active workstation theme info (`ui->get_theme_info`).
[[nodiscard]] inline std::expected<GridLockThemeInfo, GridLockStatus> getThemeInfo(
    const gridlock_host_api_t* host) noexcept {
  if (host == nullptr || host->ui == nullptr || host->ui->get_theme_info == nullptr) {
    return std::unexpected(GRIDLOCK_ERR_UNSUPPORTED);
  }
  GridLockThemeInfo theme{};
  theme.struct_size = static_cast<uint32_t>(sizeof(GridLockThemeInfo));
  const GridLockStatus st = host->ui->get_theme_info(host->host_ctx, &theme);
  if (st != GRIDLOCK_OK) return std::unexpected(st);
  return theme;
}

/// @brief Displays a host toast notification (`ui->show_toast`).
inline GridLockStatus showToast(const gridlock_host_api_t* host,
                                GridLockDialogSeverity severity,
                                std::string_view title,
                                std::string_view body,
                                int32_t durationMs = 2500) {
  if (host == nullptr || host->ui == nullptr || host->ui->show_toast == nullptr) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
  if (detail::hasEmbeddedNul(title) || detail::hasEmbeddedNul(body)) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  const std::string t(title);
  const std::string b(body);
  return host->ui->show_toast(host->host_ctx, severity, t.c_str(), b.c_str(), durationMs);
}

/// @brief Publishes a structured JSON event (`ui->emit_structured_event`).
inline GridLockStatus emitStructuredEvent(const gridlock_host_api_t* host,
                                          std::string_view channel,
                                          std::string_view jsonPayload) {
  if (host == nullptr || host->ui == nullptr || host->ui->emit_structured_event == nullptr) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
  if (channel.empty() || detail::hasEmbeddedNul(channel) || detail::hasEmbeddedNul(jsonPayload)) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  const std::string ch(channel);
  const std::string payload(jsonPayload);
  return host->ui->emit_structured_event(host->host_ctx, ch.c_str(), payload.c_str());
}

/// @brief Opens or reuses a virtual editor buffer (`buf->open_virtual`).
[[nodiscard]] inline std::expected<gridlock_buf_id_t, GridLockStatus> openVirtualBuffer(
    const gridlock_host_api_t* host,
    std::string_view uri,
    std::string_view title,
    uint32_t flags) {
  if (host == nullptr || host->buf == nullptr || host->buf->open_virtual == nullptr) {
    return std::unexpected(GRIDLOCK_ERR_UNSUPPORTED);
  }
  if (uri.empty() || detail::hasEmbeddedNul(uri) || detail::hasEmbeddedNul(title)) {
    return std::unexpected(GRIDLOCK_ERR_INVALID_ARG);
  }
  const std::string u(uri);
  const std::string t(title);
  gridlock_buf_id_t bufId = GRIDLOCK_INVALID_BUF_ID;
  const GridLockStatus st = host->buf->open_virtual(host->host_ctx, u.c_str(), t.c_str(), flags, &bufId);
  if (st != GRIDLOCK_OK) return std::unexpected(st);
  return bufId;
}

/// @brief Replaces lines `[startLine, endLine)` in `bufId` (`buf->set_lines`).
inline GridLockStatus setBufferLines(const gridlock_host_api_t* host,
                                     gridlock_buf_id_t bufId,
                                     int32_t startLine,
                                     int32_t endLine,
                                     std::span<const std::string> lines) {
  if (host == nullptr || host->buf == nullptr || host->buf->set_lines == nullptr) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
  std::vector<const char*> ptrs;
  ptrs.reserve(lines.size());
  for (const auto& line : lines) ptrs.push_back(line.c_str());
  return host->buf->set_lines(
      host->host_ctx, bufId, startLine, endLine, ptrs.empty() ? nullptr : ptrs.data(), ptrs.size());
}

/// @brief Returns true when `host` advertises ABI v2.2+ and provides a valid `lang` sub-table.
[[nodiscard]] inline bool hasLangApi(const gridlock_host_api_t* host) noexcept {
  if (host == nullptr) return false;
  if (GRIDLOCK_API_VERSION_MAJOR(host->api_version) != kAbiMajor ||
      GRIDLOCK_API_VERSION_MINOR(host->api_version) < 2u) {
    return false;
  }
  if (host->struct_size < static_cast<uint32_t>(offsetof(gridlock_host_api_t, lang) + sizeof(host->lang))) {
    return false;
  }
  return host->lang != nullptr &&
         host->lang->struct_size >= static_cast<uint32_t>(sizeof(gridlock_lang_api_t));
}

/// @brief Registers a v2.2 highlight, injection, and fold provider (`lang->register_highlight_provider`).
[[nodiscard]] inline std::expected<uint64_t, GridLockStatus> registerHighlightProvider(
    const gridlock_host_api_t* host,
    std::string_view providerId,
    int32_t priority,
    std::span<const std::string_view> extensions,
    std::span<const std::string_view> languageIds,
    gridlock_provide_document_data_fn_t callback,
    void* userData = nullptr,
    gridlock_lang_user_data_destroy_fn_t destroyUserData = nullptr) {
  if (!hasLangApi(host) || host->lang->register_highlight_provider == nullptr) {
    return std::unexpected(GRIDLOCK_ERR_UNSUPPORTED);
  }
  if (providerId.empty() || callback == nullptr || detail::hasEmbeddedNul(providerId)) {
    return std::unexpected(GRIDLOCK_ERR_INVALID_ARG);
  }
  std::string ownedId(providerId);
  std::vector<std::string> ownedExts;
  ownedExts.reserve(extensions.size());
  std::vector<const char*> extPtrs;
  extPtrs.reserve(extensions.size());
  for (std::string_view e : extensions) {
    if (e.empty() || detail::hasEmbeddedNul(e)) return std::unexpected(GRIDLOCK_ERR_INVALID_ARG);
    ownedExts.emplace_back(e);
    extPtrs.push_back(ownedExts.back().c_str());
  }
  std::vector<std::string> ownedLangs;
  ownedLangs.reserve(languageIds.size());
  std::vector<const char*> langPtrs;
  langPtrs.reserve(languageIds.size());
  for (std::string_view l : languageIds) {
    if (l.empty() || detail::hasEmbeddedNul(l)) return std::unexpected(GRIDLOCK_ERR_INVALID_ARG);
    ownedLangs.emplace_back(l);
    langPtrs.push_back(ownedLangs.back().c_str());
  }
  gridlock_lang_highlight_provider_desc_t desc{};
  desc.struct_size = static_cast<uint32_t>(sizeof(desc));
  desc.priority = priority;
  desc.provider_id_utf8 = ownedId.c_str();
  desc.extensions_utf8 = extPtrs.empty() ? nullptr : extPtrs.data();
  desc.extension_count = extPtrs.size();
  desc.language_ids_utf8 = langPtrs.empty() ? nullptr : langPtrs.data();
  desc.language_id_count = langPtrs.size();
  desc.user_data = userData;
  desc.provide_document_data = callback;
  desc.destroy_user_data = destroyUserData;

  uint64_t handle = GRIDLOCK_LANG_INVALID_PROVIDER_ID;
  const GridLockStatus st = host->lang->register_highlight_provider(host->host_ctx, &desc, &handle);
  if (st != GRIDLOCK_OK) return std::unexpected(st);
  return handle;
}

/// @brief Unregisters a previously registered highlight provider (`lang->unregister_highlight_provider`).
inline GridLockStatus unregisterHighlightProvider(const gridlock_host_api_t* host,
                                                  uint64_t providerHandle) noexcept {
  if (!hasLangApi(host) || host->lang->unregister_highlight_provider == nullptr) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
  return host->lang->unregister_highlight_provider(host->host_ctx, providerHandle);
}

/// @brief Registers a v2.2 document outline provider (`lang->register_outline_provider`).
[[nodiscard]] inline std::expected<uint64_t, GridLockStatus> registerOutlineProvider(
    const gridlock_host_api_t* host,
    std::string_view providerId,
    int32_t priority,
    std::span<const std::string_view> extensions,
    std::span<const std::string_view> languageIds,
    gridlock_provide_outline_fn_t callback,
    void* userData = nullptr,
    gridlock_lang_user_data_destroy_fn_t destroyUserData = nullptr) {
  if (!hasLangApi(host) || host->lang->register_outline_provider == nullptr) {
    return std::unexpected(GRIDLOCK_ERR_UNSUPPORTED);
  }
  if (providerId.empty() || callback == nullptr || detail::hasEmbeddedNul(providerId)) {
    return std::unexpected(GRIDLOCK_ERR_INVALID_ARG);
  }
  std::string ownedId(providerId);
  std::vector<std::string> ownedExts;
  ownedExts.reserve(extensions.size());
  std::vector<const char*> extPtrs;
  extPtrs.reserve(extensions.size());
  for (std::string_view e : extensions) {
    if (e.empty() || detail::hasEmbeddedNul(e)) return std::unexpected(GRIDLOCK_ERR_INVALID_ARG);
    ownedExts.emplace_back(e);
    extPtrs.push_back(ownedExts.back().c_str());
  }
  std::vector<std::string> ownedLangs;
  ownedLangs.reserve(languageIds.size());
  std::vector<const char*> langPtrs;
  langPtrs.reserve(languageIds.size());
  for (std::string_view l : languageIds) {
    if (l.empty() || detail::hasEmbeddedNul(l)) return std::unexpected(GRIDLOCK_ERR_INVALID_ARG);
    ownedLangs.emplace_back(l);
    langPtrs.push_back(ownedLangs.back().c_str());
  }
  gridlock_lang_outline_provider_desc_t desc{};
  desc.struct_size = static_cast<uint32_t>(sizeof(desc));
  desc.priority = priority;
  desc.provider_id_utf8 = ownedId.c_str();
  desc.extensions_utf8 = extPtrs.empty() ? nullptr : extPtrs.data();
  desc.extension_count = extPtrs.size();
  desc.language_ids_utf8 = langPtrs.empty() ? nullptr : langPtrs.data();
  desc.language_id_count = langPtrs.size();
  desc.user_data = userData;
  desc.provide_outline = callback;
  desc.destroy_user_data = destroyUserData;

  uint64_t handle = GRIDLOCK_LANG_INVALID_PROVIDER_ID;
  const GridLockStatus st = host->lang->register_outline_provider(host->host_ctx, &desc, &handle);
  if (st != GRIDLOCK_OK) return std::unexpected(st);
  return handle;
}

/// @brief Unregisters a previously registered outline provider (`lang->unregister_outline_provider`).
inline GridLockStatus unregisterOutlineProvider(const gridlock_host_api_t* host,
                                                uint64_t providerHandle) noexcept {
  if (!hasLangApi(host) || host->lang->unregister_outline_provider == nullptr) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
  return host->lang->unregister_outline_provider(host->host_ctx, providerHandle);
}

/// @brief Requests debounced re-evaluation for a matching open buffer (`lang->notify_document_changed`).
inline GridLockStatus notifyLanguageDocumentChanged(const gridlock_host_api_t* host,
                                                    std::string_view filePath = {}) {
  if (!hasLangApi(host) || host->lang->notify_document_changed == nullptr) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
  if (detail::hasEmbeddedNul(filePath)) return GRIDLOCK_ERR_INVALID_ARG;
  if (filePath.empty()) return host->lang->notify_document_changed(host->host_ctx, nullptr);
  const std::string owned(filePath);
  return host->lang->notify_document_changed(host->host_ctx, owned.c_str());
}

/// @brief Returns true when `host` advertises ABI v2.2+ and provides a valid `ide` sub-table.
[[nodiscard]] inline bool hasIdeApi(const gridlock_host_api_t* host) noexcept {
  if (host == nullptr) return false;
  if (GRIDLOCK_API_VERSION_MAJOR(host->api_version) != kAbiMajor ||
      GRIDLOCK_API_VERSION_MINOR(host->api_version) < 2u) {
    return false;
  }
  if (host->struct_size < static_cast<uint32_t>(offsetof(gridlock_host_api_t, ide) + sizeof(host->ide))) {
    return false;
  }
  return host->ide != nullptr &&
         host->ide->struct_size >= static_cast<uint32_t>(sizeof(gridlock_ide_api_t));
}

/// @brief Registers a v2.2 build-system provider (`ide->register_build_provider`).
[[nodiscard]] inline std::expected<uint64_t, GridLockStatus> registerBuildProvider(
    const gridlock_host_api_t* host,
    const gridlock_build_provider_desc_t& desc) noexcept {
  if (!hasIdeApi(host) || host->ide->register_build_provider == nullptr) {
    return std::unexpected(GRIDLOCK_ERR_UNSUPPORTED);
  }
  uint64_t handle = GRIDLOCK_IDE_INVALID_HANDLE;
  const GridLockStatus st = host->ide->register_build_provider(host->host_ctx, &desc, &handle);
  if (st != GRIDLOCK_OK) return std::unexpected(st);
  return handle;
}

/// @brief Unregisters a build-system provider (`ide->unregister_build_provider`).
inline GridLockStatus unregisterBuildProvider(const gridlock_host_api_t* host,
                                              uint64_t handle) noexcept {
  if (!hasIdeApi(host) || host->ide->unregister_build_provider == nullptr) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
  return host->ide->unregister_build_provider(host->host_ctx, handle);
}

/// @brief Registers a v2.2 refactor provider (`ide->register_refactor_provider`).
[[nodiscard]] inline std::expected<uint64_t, GridLockStatus> registerRefactorProvider(
    const gridlock_host_api_t* host,
    const gridlock_refactor_provider_desc_t& desc) noexcept {
  if (!hasIdeApi(host) || host->ide->register_refactor_provider == nullptr) {
    return std::unexpected(GRIDLOCK_ERR_UNSUPPORTED);
  }
  uint64_t handle = GRIDLOCK_IDE_INVALID_HANDLE;
  const GridLockStatus st = host->ide->register_refactor_provider(host->host_ctx, &desc, &handle);
  if (st != GRIDLOCK_OK) return std::unexpected(st);
  return handle;
}

/// @brief Unregisters a refactor provider (`ide->unregister_refactor_provider`).
inline GridLockStatus unregisterRefactorProvider(const gridlock_host_api_t* host,
                                                 uint64_t handle) noexcept {
  if (!hasIdeApi(host) || host->ide->unregister_refactor_provider == nullptr) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
  return host->ide->unregister_refactor_provider(host->host_ctx, handle);
}

/// @brief Registers a v2.2 declarative LSP server profile (`ide->register_lsp_server_profile`).
[[nodiscard]] inline std::expected<uint64_t, GridLockStatus> registerLspServerProfile(
    const gridlock_host_api_t* host,
    const gridlock_lsp_server_profile_desc_t& desc) noexcept {
  if (!hasIdeApi(host) || host->ide->register_lsp_server_profile == nullptr) {
    return std::unexpected(GRIDLOCK_ERR_UNSUPPORTED);
  }
  uint64_t handle = GRIDLOCK_IDE_INVALID_HANDLE;
  const GridLockStatus st = host->ide->register_lsp_server_profile(host->host_ctx, &desc, &handle);
  if (st != GRIDLOCK_OK) return std::unexpected(st);
  return handle;
}

/// @brief Unregisters a declarative LSP server profile (`ide->unregister_lsp_server_profile`).
inline GridLockStatus unregisterLspServerProfile(const gridlock_host_api_t* host,
                                                 uint64_t handle) noexcept {
  if (!hasIdeApi(host) || host->ide->unregister_lsp_server_profile == nullptr) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
  return host->ide->unregister_lsp_server_profile(host->host_ctx, handle);
}

/// @brief Registers a v2.2 code formatter (`ide->register_formatter`).
[[nodiscard]] inline std::expected<uint64_t, GridLockStatus> registerFormatter(
    const gridlock_host_api_t* host,
    const gridlock_formatter_desc_t& desc) noexcept {
  if (!hasIdeApi(host) || host->ide->register_formatter == nullptr) {
    return std::unexpected(GRIDLOCK_ERR_UNSUPPORTED);
  }
  uint64_t handle = GRIDLOCK_IDE_INVALID_HANDLE;
  const GridLockStatus st = host->ide->register_formatter(host->host_ctx, &desc, &handle);
  if (st != GRIDLOCK_OK) return std::unexpected(st);
  return handle;
}

/// @brief Unregisters a code formatter (`ide->unregister_formatter`).
inline GridLockStatus unregisterFormatter(const gridlock_host_api_t* host,
                                          uint64_t handle) noexcept {
  if (!hasIdeApi(host) || host->ide->unregister_formatter == nullptr) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
  return host->ide->unregister_formatter(host->host_ctx, handle);
}

/// @brief Registers a v2.2 file-tree icon (`ide->register_file_icon`).
[[nodiscard]] inline std::expected<uint64_t, GridLockStatus> registerFileIcon(
    const gridlock_host_api_t* host,
    const gridlock_file_icon_desc_t& desc) noexcept {
  if (!hasIdeApi(host) || host->ide->register_file_icon == nullptr) {
    return std::unexpected(GRIDLOCK_ERR_UNSUPPORTED);
  }
  uint64_t handle = GRIDLOCK_IDE_INVALID_HANDLE;
  const GridLockStatus st = host->ide->register_file_icon(host->host_ctx, &desc, &handle);
  if (st != GRIDLOCK_OK) return std::unexpected(st);
  return handle;
}

/// @brief Unregisters a file-tree icon (`ide->unregister_file_icon`).
inline GridLockStatus unregisterFileIcon(const gridlock_host_api_t* host,
                                         uint64_t handle) noexcept {
  if (!hasIdeApi(host) || host->ide->unregister_file_icon == nullptr) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
  return host->ide->unregister_file_icon(host->host_ctx, handle);
}

/// @brief Registers v2.2 language metadata (`ide->register_language_metadata`).
[[nodiscard]] inline std::expected<uint64_t, GridLockStatus> registerLanguageMetadata(
    const gridlock_host_api_t* host,
    const gridlock_lang_metadata_desc_t& desc) noexcept {
  if (!hasIdeApi(host) || host->ide->register_language_metadata == nullptr) {
    return std::unexpected(GRIDLOCK_ERR_UNSUPPORTED);
  }
  uint64_t handle = GRIDLOCK_IDE_INVALID_HANDLE;
  const GridLockStatus st = host->ide->register_language_metadata(host->host_ctx, &desc, &handle);
  if (st != GRIDLOCK_OK) return std::unexpected(st);
  return handle;
}

/// @brief Unregisters language metadata (`ide->unregister_language_metadata`).
inline GridLockStatus unregisterLanguageMetadata(const gridlock_host_api_t* host,
                                                 uint64_t handle) noexcept {
  if (!hasIdeApi(host) || host->ide->unregister_language_metadata == nullptr) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
  return host->ide->unregister_language_metadata(host->host_ctx, handle);
}

/// @brief Registers a v2.2 compiler/tool diagnostic parser (`ide->register_diagnostic_parser`).
[[nodiscard]] inline std::expected<uint64_t, GridLockStatus> registerDiagnosticParser(
    const gridlock_host_api_t* host,
    const gridlock_diag_parser_desc_t& desc) noexcept {
  if (!hasIdeApi(host) || host->ide->register_diagnostic_parser == nullptr) {
    return std::unexpected(GRIDLOCK_ERR_UNSUPPORTED);
  }
  uint64_t handle = GRIDLOCK_IDE_INVALID_HANDLE;
  const GridLockStatus st = host->ide->register_diagnostic_parser(host->host_ctx, &desc, &handle);
  if (st != GRIDLOCK_OK) return std::unexpected(st);
  return handle;
}

/// @brief Unregisters a compiler/tool diagnostic parser (`ide->unregister_diagnostic_parser`).
inline GridLockStatus unregisterDiagnosticParser(const gridlock_host_api_t* host,
                                                 uint64_t handle) noexcept {
  if (!hasIdeApi(host) || host->ide->unregister_diagnostic_parser == nullptr) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
  return host->ide->unregister_diagnostic_parser(host->host_ctx, handle);
}

/// @brief Non-owning C++23 facade over `const gridlock_host_api_t*`.
class HostView {
 public:
  constexpr explicit HostView(const gridlock_host_api_t* host) noexcept : m_host(host) {}
  [[nodiscard]] constexpr const gridlock_host_api_t* raw() const noexcept { return m_host; }
  [[nodiscard]] GridLockStatus validate() const noexcept { return validateHostAbi(m_host); }

  GridLockStatus log(GridLockLogLevel level, std::string_view msg) const noexcept {
    return logMessage(m_host, level, msg);
  }
  [[nodiscard]] std::expected<int32_t, GridLockStatus> activeRank() const noexcept {
    return gridlock::plugin::activeRank(m_host);
  }
  [[nodiscard]] std::expected<int32_t, GridLockStatus> rankCount() const noexcept {
    return gridlock::plugin::rankCount(m_host);
  }
  [[nodiscard]] std::expected<std::string, GridLockStatus> evalExpr(
      int32_t rank, std::string_view expr) const {
    return gridlock::plugin::evalExpr(m_host, rank, expr);
  }
  [[nodiscard]] std::expected<size_t, GridLockStatus> readBytes(
      int32_t rank, uint64_t address, std::span<std::byte> out) const noexcept {
    return gridlock::plugin::readBytes(m_host, rank, address, out);
  }
  [[nodiscard]] std::expected<size_t, GridLockStatus> writeBytes(
      int32_t rank, uint64_t address, std::span<const std::byte> data) const noexcept {
    return gridlock::plugin::writeBytes(m_host, rank, address, data);
  }
  template <typename T>
    requires std::is_trivially_copyable_v<T>
  [[nodiscard]] std::expected<T, GridLockStatus> readPod(int32_t rank, uint64_t address) const noexcept {
    return gridlock::plugin::readPod<T>(m_host, rank, address);
  }
  [[nodiscard]] std::expected<GridLockTypeInfo, GridLockStatus> queryTypeInfo(
      int32_t rank, std::string_view expr) const {
    return gridlock::plugin::queryTypeInfo(m_host, rank, expr);
  }
  [[nodiscard]] std::expected<GridLockContiguousRange, GridLockStatus> resolveContiguousRange(
      int32_t rank, std::string_view expr) const {
    return gridlock::plugin::resolveContiguousRange(m_host, rank, expr);
  }
  [[nodiscard]] std::expected<GridLockThemeInfo, GridLockStatus> themeInfo() const noexcept {
    return gridlock::plugin::getThemeInfo(m_host);
  }
  GridLockStatus toast(GridLockDialogSeverity severity,
                       std::string_view title,
                       std::string_view body,
                       int32_t durationMs = 2500) const {
    return showToast(m_host, severity, title, body, durationMs);
  }
  GridLockStatus emitEvent(std::string_view channel, std::string_view jsonPayload) const {
    return emitStructuredEvent(m_host, channel, jsonPayload);
  }
  [[nodiscard]] bool supportsLangProviders() const noexcept { return hasLangApi(m_host); }
  [[nodiscard]] std::expected<uint64_t, GridLockStatus> registerHighlightProvider(
      std::string_view providerId,
      int32_t priority,
      std::span<const std::string_view> extensions,
      std::span<const std::string_view> languageIds,
      gridlock_provide_document_data_fn_t callback,
      void* userData = nullptr,
      gridlock_lang_user_data_destroy_fn_t destroyUserData = nullptr) const {
    return gridlock::plugin::registerHighlightProvider(
        m_host, providerId, priority, extensions, languageIds, callback, userData, destroyUserData);
  }
  GridLockStatus unregisterHighlightProvider(uint64_t providerHandle) const noexcept {
    return gridlock::plugin::unregisterHighlightProvider(m_host, providerHandle);
  }
  [[nodiscard]] std::expected<uint64_t, GridLockStatus> registerOutlineProvider(
      std::string_view providerId,
      int32_t priority,
      std::span<const std::string_view> extensions,
      std::span<const std::string_view> languageIds,
      gridlock_provide_outline_fn_t callback,
      void* userData = nullptr,
      gridlock_lang_user_data_destroy_fn_t destroyUserData = nullptr) const {
    return gridlock::plugin::registerOutlineProvider(
        m_host, providerId, priority, extensions, languageIds, callback, userData, destroyUserData);
  }
  GridLockStatus unregisterOutlineProvider(uint64_t providerHandle) const noexcept {
    return gridlock::plugin::unregisterOutlineProvider(m_host, providerHandle);
  }
  GridLockStatus notifyDocumentChanged(std::string_view filePath = {}) const {
    return notifyLanguageDocumentChanged(m_host, filePath);
  }
  [[nodiscard]] bool supportsIdeProviders() const noexcept { return hasIdeApi(m_host); }
  [[nodiscard]] std::expected<uint64_t, GridLockStatus> registerBuildProvider(
      const gridlock_build_provider_desc_t& desc) const noexcept {
    return gridlock::plugin::registerBuildProvider(m_host, desc);
  }
  GridLockStatus unregisterBuildProvider(uint64_t handle) const noexcept {
    return gridlock::plugin::unregisterBuildProvider(m_host, handle);
  }
  [[nodiscard]] std::expected<uint64_t, GridLockStatus> registerRefactorProvider(
      const gridlock_refactor_provider_desc_t& desc) const noexcept {
    return gridlock::plugin::registerRefactorProvider(m_host, desc);
  }
  GridLockStatus unregisterRefactorProvider(uint64_t handle) const noexcept {
    return gridlock::plugin::unregisterRefactorProvider(m_host, handle);
  }
  [[nodiscard]] std::expected<uint64_t, GridLockStatus> registerLspServerProfile(
      const gridlock_lsp_server_profile_desc_t& desc) const noexcept {
    return gridlock::plugin::registerLspServerProfile(m_host, desc);
  }
  GridLockStatus unregisterLspServerProfile(uint64_t handle) const noexcept {
    return gridlock::plugin::unregisterLspServerProfile(m_host, handle);
  }
  [[nodiscard]] std::expected<uint64_t, GridLockStatus> registerFormatter(
      const gridlock_formatter_desc_t& desc) const noexcept {
    return gridlock::plugin::registerFormatter(m_host, desc);
  }
  GridLockStatus unregisterFormatter(uint64_t handle) const noexcept {
    return gridlock::plugin::unregisterFormatter(m_host, handle);
  }
  [[nodiscard]] std::expected<uint64_t, GridLockStatus> registerFileIcon(
      const gridlock_file_icon_desc_t& desc) const noexcept {
    return gridlock::plugin::registerFileIcon(m_host, desc);
  }
  GridLockStatus unregisterFileIcon(uint64_t handle) const noexcept {
    return gridlock::plugin::unregisterFileIcon(m_host, handle);
  }
  [[nodiscard]] std::expected<uint64_t, GridLockStatus> registerLanguageMetadata(
      const gridlock_lang_metadata_desc_t& desc) const noexcept {
    return gridlock::plugin::registerLanguageMetadata(m_host, desc);
  }
  GridLockStatus unregisterLanguageMetadata(uint64_t handle) const noexcept {
    return gridlock::plugin::unregisterLanguageMetadata(m_host, handle);
  }
  [[nodiscard]] std::expected<uint64_t, GridLockStatus> registerDiagnosticParser(
      const gridlock_diag_parser_desc_t& desc) const noexcept {
    return gridlock::plugin::registerDiagnosticParser(m_host, desc);
  }
  GridLockStatus unregisterDiagnosticParser(uint64_t handle) const noexcept {
    return gridlock::plugin::unregisterDiagnosticParser(m_host, handle);
  }

 private:
  const gridlock_host_api_t* m_host = nullptr;
};

}  // namespace gridlock::plugin

/// @brief Exports `gridlock_plugin_init` with `GRIDLOCK_PLUGIN_EXPORT`, `GRIDLOCK_CALL`, and exception firewall.
#define GRIDLOCK_DEFINE_PLUGIN_INIT(init_fn)                                                   \
  extern "C" GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(        \
      const gridlock_host_api_t* host, gridlock_plugin_descriptor_t* out_desc) {              \
    return ::gridlock::plugin::catchToStatus([&]() { return (init_fn)(host, out_desc); });    \
  }

#endif /* GRIDLOCK_PLUGIN_CPP_HELPERS_HPP */
