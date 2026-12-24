#pragma once

#include "apmod/types.hpp"

#include <windows.h>
#include <filesystem>
#include <string>
#include <vector>

namespace manager {

enum class Pick { Library, Mod, Catalog, Backup, Restore, SaveManifest, CheckManifest, Player, Log };

std::wstring wide(const std::string& text);
std::wstring search_text(HWND edit);
bool matches_search(const apmod::IndexedMod& mod, const std::wstring& query);
std::filesystem::path choose(HWND owner, Pick action);
std::string pick_comparison(HWND owner, const apmod::LibraryIndex& library, const apmod::IndexedMod& first);
std::string pick_removed(HWND owner, const std::vector<std::string>& names);
bool manage_presets(HWND owner, const std::filesystem::path& root);
void inspect_integrity(HWND owner, const std::filesystem::path& root);
void inspect_dx12(HWND owner);

} // namespace manager
