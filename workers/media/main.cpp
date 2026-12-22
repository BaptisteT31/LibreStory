// SPDX-License-Identifier: GPL-3.0-only
// Decodes media for the editor in a process of its own. Not started by hand.
#include "workers/media/serve.hpp"

int main() {
    const auto end = librestory::ServiceEnd::connect(librestory::commandLine());
    return end ? librestory::serveMedia(*end) : 1;
}
