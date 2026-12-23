// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <filesystem>

// Makes an empty file that even a program in an AppContainer may write.
bool openMark(const std::filesystem::path&);
