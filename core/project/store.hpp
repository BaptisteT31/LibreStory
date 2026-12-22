// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "core/edit/session.hpp"
#include "core/project/files.hpp"

namespace librestory {

struct OpenReport {
    bool previousGeneration = false; // the current manifest was missing or damaged
    bool tornTail = false;           // an interrupted write was discarded
    bool damagedJournal = false;     // complete records after this point are unreadable
};

// Saves one project in one folder:
//   project.json        the current generation
//   project.prev.json   the generation before it
//   journal-N.log       every edit made after revision N
// The journals of both generations are kept, so either one can be brought up to
// date. If damage was found the store refuses to write, and create() can save the
// recovered session to another folder.
class ProjectStore {
public:
    struct Opened;

    // The folder must exist and must not contain a project.
    static Result<ProjectStore> create(std::shared_ptr<Files>, std::filesystem::path folder, const Session&);
    static Result<Opened> open(std::shared_ptr<Files>, std::filesystem::path folder);

    // Make the result of one edit durable. If an earlier change was not stored,
    // for example after a full disk, this saves a complete generation instead.
    // On failure the session keeps the edit and the stored project stays valid.
    Result<std::uint64_t> record(const Session&, const ChangeSet&);
    // Write a new generation.
    Result<std::uint64_t> save(const Session&);

    std::uint64_t storedRevision() const { return stored_; }
    bool readOnly() const { return readOnly_; }

private:
    ProjectStore() = default;
    std::filesystem::path journal(std::uint64_t base) const;
    bool replay(Session&, OpenReport&);

    std::shared_ptr<Files> files_;
    std::filesystem::path folder_;
    std::shared_ptr<void> lock_;
    std::uint64_t base_ = 0;   // revision where the current journal starts
    std::uint64_t stored_ = 0; // last durable revision
    std::uint64_t chain_ = 0;  // checksum of the last valid record
    std::uint64_t valid_ = 0;  // journal bytes up to that record
    bool readOnly_ = false;
    bool outdated_ = false; // the current manifest has an older schema
};

struct ProjectStore::Opened {
    ProjectStore store;
    Session session;
    OpenReport report;
};

} // namespace librestory
