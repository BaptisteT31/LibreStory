// SPDX-License-Identifier: GPL-3.0-only
#include "tests/workers/mark.hpp"

#include <windows.h>
#include <sddl.h>

bool openMark(const std::filesystem::path& path) {
    SECURITY_ATTRIBUTES access{sizeof access, nullptr, FALSE};
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;FA;;;WD)(A;;FA;;;AC)", SDDL_REVISION_1,
                                                              &access.lpSecurityDescriptor, nullptr))
        return false;
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, &access, CREATE_ALWAYS, 0, nullptr);
    LocalFree(access.lpSecurityDescriptor);
    return file != INVALID_HANDLE_VALUE && CloseHandle(file);
}
