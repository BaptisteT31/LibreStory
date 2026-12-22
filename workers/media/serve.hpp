// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <functional>
#include <string>

#include "platform/windows/service.hpp"

namespace librestory {

// Answers requests until the editor is gone. The hook sees the path of each file
// before it is opened, so that a test program can fail on purpose.
int serveMedia(ServiceEnd&, const std::function<void(ServiceEnd&, const std::string& path)>& hook = {});

} // namespace librestory
