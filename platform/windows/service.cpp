// SPDX-License-Identifier: GPL-3.0-only
#include "platform/windows/service.hpp"

#include <windows.h>
#include <userenv.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cwchar>
#include <vector>

namespace librestory {
namespace {

struct Close {
    void operator()(void* handle) const { CloseHandle(handle); }
};
using Handle = std::unique_ptr<void, Close>;
struct Unmap {
    void operator()(void* view) const { UnmapViewOfFile(view); }
};

Handle own(HANDLE handle) { return Handle(handle == INVALID_HANDLE_VALUE ? nullptr : handle); }

bool writeAll(HANDLE file, const void* data, std::size_t size) {
    for (auto* at = static_cast<const char*>(data); size;) {
        DWORD done = 0;
        if (!WriteFile(file, at, static_cast<DWORD>(std::min<std::size_t>(size, 1u << 20)), &done, nullptr) || !done) return false;
        at += done;
        size -= done;
    }
    return true;
}

bool readAll(HANDLE file, void* data, std::size_t size) {
    for (auto* at = static_cast<char*>(data); size;) {
        DWORD done = 0;
        if (!ReadFile(file, at, static_cast<DWORD>(std::min<std::size_t>(size, 1u << 20)), &done, nullptr) || !done) return false;
        at += done;
        size -= done;
    }
    return true;
}

// The identity of the media process. Windows keeps one small registration for
// each user, and refuses to start the process without it. Null after an error.
PSID container() {
    static const PSID identity = [] {
        const wchar_t* name = L"LibreStory.Media";
        PSID made = nullptr;
        const HRESULT result = CreateAppContainerProfile(name, L"LibreStory media", L"Reads media files for LibreStory", nullptr, 0, &made);
        if (result == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS) && FAILED(DeriveAppContainerSidFromAppContainerName(name, &made))) return PSID{};
        return made;
    }();
    return identity;
}

class Borrowed : public ByteSource {
public:
    explicit Borrowed(Handle file) : file_(std::move(file)) {}
    std::int64_t size() override {
        LARGE_INTEGER size{};
        return GetFileSizeEx(file_.get(), &size) ? size.QuadPart : -1;
    }
    int read(std::int64_t position, void* data, int size) override {
        OVERLAPPED at{};
        at.Offset = static_cast<DWORD>(position & 0xffffffff);
        at.OffsetHigh = static_cast<DWORD>(position >> 32);
        DWORD done = 0;
        if (ReadFile(file_.get(), data, static_cast<DWORD>(size), &done, &at)) return static_cast<int>(done);
        return GetLastError() == ERROR_HANDLE_EOF ? 0 : -1;
    }

private:
    Handle file_;
};

class Process : public Service {
public:
    ~Process() override {
        if (pending_) {
            CancelIo(answers_.get());
            DWORD ignored = 0;
            GetOverlappedResult(answers_.get(), &overlapped_, &ignored, TRUE);
        }
        if (process_) {
            TerminateProcess(process_.get(), 1);
            WaitForSingleObject(process_.get(), 5000); // its files are closed after this
        }
    }

    bool start(const std::filesystem::path& program, const ServiceLimits& limits) {
        SECURITY_ATTRIBUTES inherited{sizeof inherited, nullptr, TRUE};
        HANDLE read = nullptr, write = nullptr;
        if (!CreatePipe(&read, &write, &inherited, 1u << 16)) return false;
        const Handle requestsEnd = own(read);
        requests_ = own(write);
        if (!CreatePipe(&read, &write, &inherited, 4096)) return false;
        const Handle cancelsEnd = own(read);
        cancels_ = own(write);
        // Only a named pipe can be read with a time limit.
        static std::atomic<unsigned> count{0};
        const std::wstring name = L"\\\\.\\pipe\\librestory-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                  std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(++count);
        answers_ = own(CreateNamedPipeW(name.c_str(), PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                        PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 0, 4u << 20, 0, nullptr));
        const Handle answersEnd = own(CreateFileW(name.c_str(), GENERIC_WRITE, 0, &inherited, OPEN_EXISTING, 0, nullptr));
        // Only reserved. The pages exist once this side asks for them.
        const Handle memoryEnd = own(CreateFileMappingW(INVALID_HANDLE_VALUE, &inherited, PAGE_READWRITE | SEC_RESERVE,
                                                        0, static_cast<DWORD>(sharedBytes), nullptr));
        if (!memoryEnd) return false;
        shared_.reset(MapViewOfFile(memoryEnd.get(), FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sharedBytes));
        event_ = own(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        job_ = own(CreateJobObjectW(nullptr, nullptr));
        if (!shared_ || !answers_ || !answersEnd || !event_ || !job_) return false;
        SetHandleInformation(requests_.get(), HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(cancels_.get(), HANDLE_FLAG_INHERIT, 0);

        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
        limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS |
                                                 JOB_OBJECT_LIMIT_PROCESS_MEMORY | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
        limit.BasicLimitInformation.ActiveProcessLimit = 1;
        limit.ProcessMemoryLimit = limits.memory;
        if (!SetInformationJobObject(job_.get(), JobObjectExtendedLimitInformation, &limit, sizeof limit)) return false;

        std::array<HANDLE, 4> handles{requestsEnd.get(), answersEnd.get(), cancelsEnd.get(), memoryEnd.get()};
        std::wstring command = L"\"" + program.wstring() + L"\" --pipes";
        for (const HANDLE handle : handles) command += L" " + std::to_wstring(reinterpret_cast<std::uintptr_t>(handle));
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 3, 0, &size);
        std::vector<char> memory(size);
        auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(memory.data());
        SECURITY_CAPABILITIES none{container(), nullptr, 0, 0};
        if (!none.AppContainerSid || !InitializeProcThreadAttributeList(attributes, 3, 0, &size)) return false;
        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = sizeof startup;
        startup.lpAttributeList = attributes;
        PROCESS_INFORMATION made{};
        // In the job from the start, so that it cannot outlive this program.
        HANDLE job = job_.get();
        const bool started =
            UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles.data(), sizeof handles, nullptr, nullptr) &&
            UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &none, sizeof none, nullptr, nullptr) &&
            UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &job, sizeof job, nullptr, nullptr) &&
            CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, TRUE,
                           CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                           &startup.StartupInfo, &made);
        DeleteProcThreadAttributeList(attributes);
        if (!started) return false;
        process_ = own(made.hProcess);
        own(made.hThread);
        return true;
    }

    bool send(const void* data, std::size_t size) override { return writeAll(requests_.get(), data, size); }
    std::optional<std::uint64_t> lend(const std::filesystem::path& path) override {
        const Handle file = own(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
        if (!file || GetFileType(file.get()) != FILE_TYPE_DISK) return 0;
        HANDLE there = nullptr;
        if (!DuplicateHandle(GetCurrentProcess(), file.get(), process_.get(), &there, 0, FALSE, DUPLICATE_SAME_ACCESS)) return std::nullopt;
        return reinterpret_cast<std::uintptr_t>(there);
    }
    void cancel(std::uint64_t request) override { writeAll(cancels_.get(), &request, sizeof request); }

    const void* shared(std::size_t size) override {
        if (size > sharedBytes) return nullptr;
        if (size > ready_) {
            if (!VirtualAlloc(shared_.get(), size, MEM_COMMIT, PAGE_READWRITE)) return nullptr;
            ready_ = size;
        }
        return shared_.get();
    }

    Read receive(void* data, std::size_t size, std::chrono::milliseconds limit) override {
        const auto end = GetTickCount64() + static_cast<ULONGLONG>(limit.count());
        while (filled_ < size) {
            DWORD done = 0;
            if (!pending_) {
                overlapped_ = {};
                overlapped_.hEvent = event_.get();
                const auto wanted = static_cast<DWORD>(std::min<std::size_t>(size - filled_, 1u << 24));
                if (!ReadFile(answers_.get(), static_cast<char*>(data) + filled_, wanted, nullptr, &overlapped_) &&
                    GetLastError() != ERROR_IO_PENDING)
                    return Read::Gone;
                pending_ = true;
            }
            const auto now = GetTickCount64();
            if (WaitForSingleObject(event_.get(), static_cast<DWORD>(end > now ? end - now : 0)) == WAIT_TIMEOUT) return Read::Waiting;
            pending_ = false;
            if (!GetOverlappedResult(answers_.get(), &overlapped_, &done, FALSE) || !done) return Read::Gone;
            filled_ += done;
        }
        filled_ = 0;
        return Read::Done;
    }

private:
    Handle requests_, cancels_, answers_, event_, job_, process_;
    std::unique_ptr<void, Unmap> shared_;
    std::size_t ready_ = 0; // bytes of it that have pages
    OVERLAPPED overlapped_{};
    bool pending_ = false;
    std::size_t filled_ = 0;
};

} // namespace

std::unique_ptr<Service> startService(const std::filesystem::path& program, const ServiceLimits& limits) {
    auto process = std::make_unique<Process>();
    if (!process->start(program, limits)) return nullptr;
    return process;
}

std::unique_ptr<ServiceEnd> ServiceEnd::connect(const std::wstring& line) {
    const auto at = line.rfind(L"--pipes ");
    unsigned long long in = 0, out = 0, cancels = 0, memory = 0;
    if (at == std::wstring::npos || std::swscanf(line.c_str() + at, L"--pipes %llu %llu %llu %llu", &in, &out, &cancels, &memory) != 4) return nullptr;
    // A crash ends the process at once, without a dialog.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    // Windows slows down processes without a window, but the editor waits for this one.
    SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
    PROCESS_POWER_THROTTLING_STATE speed{};
    speed.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    speed.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &speed, sizeof speed);
    const auto handle = [](unsigned long long value) { return reinterpret_cast<void*>(static_cast<std::uintptr_t>(value)); };
    void* shared = MapViewOfFile(handle(memory), FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sharedBytes);
    if (!shared) return nullptr;
    return std::unique_ptr<ServiceEnd>(new ServiceEnd(handle(in), handle(out), handle(cancels), shared));
}

ServiceEnd::~ServiceEnd() {
    UnmapViewOfFile(shared_);
    for (void* handle : {in_, out_, cancels_}) CloseHandle(handle);
}
bool ServiceEnd::receive(void* data, std::size_t size) { return readAll(in_, data, size); }
bool ServiceEnd::send(const void* data, std::size_t size) { return writeAll(out_, data, size); }
std::shared_ptr<ByteSource> ServiceEnd::borrowed(std::uint64_t number) {
    return std::make_shared<Borrowed>(Handle(reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(number))));
}
std::uint64_t ServiceEnd::cancelled() {
    std::uint64_t request = 0;
    return readAll(cancels_, &request, sizeof request) ? request : 0;
}

std::filesystem::path programFolder() {
    std::wstring name(32768, L'\0');
    name.resize(GetModuleFileNameW(nullptr, name.data(), static_cast<DWORD>(name.size())));
    return std::filesystem::path(name).parent_path();
}

std::wstring commandLine() { return GetCommandLineW(); }

} // namespace librestory
