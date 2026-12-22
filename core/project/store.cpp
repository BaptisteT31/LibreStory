// SPDX-License-Identifier: GPL-3.0-only
#include "core/project/store.hpp"

#include <charconv>

#include "core/project/format.hpp"

namespace librestory {
namespace {

constexpr std::uint64_t sizeLimit = 256u << 20;
constexpr std::uint64_t journalLimit = 16u << 20;
constexpr const char* mainName = "project.json";
constexpr const char* previousName = "project.prev.json";

std::optional<std::uint64_t> number(std::string_view text, int base) {
    std::uint64_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, base);
    if (error != std::errc{} || end != text.data() + text.size()) return std::nullopt;
    return value;
}

// The base revision of a journal file name, or nothing for any other file.
std::optional<std::uint64_t> journalBase(const std::filesystem::path& path) {
    const std::string name = path.filename().string();
    if (!name.starts_with("journal-") || !name.ends_with(".log")) return std::nullopt;
    return number(std::string_view(name).substr(8, name.size() - 12), 10);
}

} // namespace

std::filesystem::path ProjectStore::journal(std::uint64_t base) const {
    return folder_ / ("journal-" + std::to_string(base) + ".log");
}

Result<ProjectStore> ProjectStore::create(std::shared_ptr<Files> files, std::filesystem::path folder,
                                          const Session& session) {
    ProjectStore store;
    store.files_ = std::move(files);
    store.folder_ = std::move(folder);
    store.lock_ = store.files_->lock(store.folder_ / "project.lock");
    if (!store.lock_) return Error::InUse;
    for (const auto& path : store.files_->list(store.folder_))
        if (path.filename() == mainName || path.filename() == previousName || journalBase(path))
            return Error::AlreadyExists;
    if (const auto saved = store.save(session); !saved) return saved.error();
    return store;
}

Result<std::uint64_t> ProjectStore::save(const Session& session) {
    if (readOnly_) return Error::ReadOnly;
    const auto current = folder_ / mainName;
    const auto temporary = folder_ / "project.tmp";
    const std::string text = format::manifest(session);
    if (!files_->write(temporary, text)) return Error::WriteFailed;
    // A stop between the two renames leaves the previous generation and its journal.
    if (files_->exists(current) && !files_->replace(current, folder_ / previousName)) return Error::WriteFailed;
    if (!files_->replace(temporary, current)) return Error::WriteFailed;
    std::uint64_t old = base_;
    // A change that never reached the journal exists only in this generation. Store
    // it twice, so that damage to one file cannot lose it. The save itself is done.
    if (stored_ != session.revision() && files_->write(temporary, text) &&
        files_->replace(temporary, folder_ / previousName))
        old = session.revision();
    base_ = stored_ = session.revision();
    outdated_ = false;
    chain_ = valid_ = 0;
    // Journals older than both generations. A leftover one is harmless.
    for (const auto& path : files_->list(folder_))
        if (const auto base = journalBase(path); base && *base != old && *base != base_) files_->remove(path);
    return stored_;
}

Result<std::uint64_t> ProjectStore::record(const Session& session, const ChangeSet& change) {
    if (readOnly_) return Error::ReadOnly;
    if (change.revision != session.revision()) return Error::StaleRevision;
    // An older version would open an older manifest and ignore what is new in its journal.
    if (change.revision != stored_ + 1 || outdated_) return save(session);
    const std::string payload = format::record({change.revision, session.nextId(), change.clips});
    const std::uint64_t chain = format::checksum(payload, chain_);
    const std::string line = std::to_string(chain) + " " + payload + "\n";
    if (valid_ + line.size() > journalLimit) return save(session);
    if (!files_->writeAt(journal(base_), valid_, line)) return Error::WriteFailed;
    chain_ = chain;
    valid_ += line.size();
    return ++stored_;
}

// Applies the valid prefix of the current journal. Returns false on damage.
bool ProjectStore::replay(Session& session, OpenReport& report) {
    chain_ = valid_ = 0;
    if (!files_->exists(journal(base_))) return true;
    const auto data = files_->read(journal(base_), sizeLimit);
    if (!data) return false;
    const std::string_view text = *data;
    while (valid_ < text.size()) {
        const auto end = text.find('\n', valid_);
        if (end == std::string_view::npos) {
            report.tornTail = true;
            return true;
        }
        const auto line = text.substr(valid_, end - valid_);
        const auto space = line.find(' ');
        if (space == std::string_view::npos) return false;
        const auto payload = line.substr(space + 1);
        const std::uint64_t chain = format::checksum(payload, chain_);
        if (number(line.substr(0, space), 10) != chain) return false;
        auto record = format::readRecord(payload);
        if (!record || record->revision != session.revision() + 1 ||
            !session.replay(record->changes, record->nextId))
            return false;
        chain_ = chain;
        valid_ = end + 1;
    }
    return true;
}

Result<ProjectStore::Opened> ProjectStore::open(std::shared_ptr<Files> files, std::filesystem::path folder) {
    ProjectStore store;
    store.files_ = std::move(files);
    store.folder_ = std::move(folder);
    const bool hasMain = store.files_->exists(store.folder_ / mainName);
    if (!hasMain && !store.files_->exists(store.folder_ / previousName)) return Error::NotFound;
    store.lock_ = store.files_->lock(store.folder_ / "project.lock");
    if (!store.lock_) return Error::InUse;
    for (const char* name : {mainName, previousName}) {
        const auto data = store.files_->read(store.folder_ / name, sizeLimit);
        if (!data) continue;
        auto manifest = format::readManifest(*data);
        // An older generation must not hide work saved by a newer version.
        if (!manifest && manifest.error() == Error::NewerVersion) return Error::NewerVersion;
        if (!manifest) continue;
        Session session = std::move(manifest).value();
        OpenReport report;
        report.previousGeneration = name == previousName;
        store.base_ = session.revision();
        store.outdated_ = !format::isCurrent(*data);
        while (true) {
            if (!store.replay(session, report)) {
                report.damagedJournal = true;
                break;
            }
            // The next generation continues from here, if it was reached.
            if (session.revision() == store.base_ || !store.files_->exists(store.journal(session.revision()))) break;
            store.base_ = session.revision();
        }
        store.stored_ = session.revision();
        // A missing current manifest is an interrupted save. A present one is damaged.
        store.readOnly_ = report.damagedJournal || (report.previousGeneration && hasMain);
        return Opened{std::move(store), std::move(session), report};
    }
    return Error::Damaged;
}

} // namespace librestory
