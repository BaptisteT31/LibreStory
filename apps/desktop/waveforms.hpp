// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QObject>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <stop_token>
#include <thread>
#include <utility>
#include <vector>

namespace librestory {

// Finds how loud files are over time, on a thread and in a media process of its
// own. The process ends when nothing is left to read.
// What it found is stored, so that a project is not read again each time it opens.
class Waveforms : public QObject {
    Q_OBJECT

public:
    static constexpr int perSecond = 100;
    struct Key {
        std::filesystem::path file;
        int stream = 0;
        friend auto operator<=>(const Key&, const Key&) = default;
    };
    // Grows while the file is read. Can be read from any thread.
    struct Shape {
        // Neither changes once a value is ready.
        std::int64_t first = 0;           // position of the first value, in values from second 0
        std::vector<std::uint8_t> values; // square root of the peak, 255 is full scale
        // Only once the file was read to the end: mean squares for integratedLoudness(),
        // left and right, for each tenth of a second from this one on.
        std::int64_t firstTenth = 0;
        std::vector<std::pair<float, float>> tenths;
        std::atomic<std::size_t> ready = 0;
        bool whole() const; // read to the end
        // Highest value between two moments in seconds, from 0 to 1.
        double peak(double from, double to) const;
    };

    using QObject::QObject;
    ~Waveforms() override;

    // The folder for finished shapes. Nothing is stored while it is empty. They have no
    // names of media files, and one that is missing or damaged is only read again.
    static std::filesystem::path& store();
    static constexpr std::uintmax_t mostStored = 200'000'000; // bytes. The oldest go first
    static void tidy(const std::filesystem::path& folder, std::uintmax_t most);

    // The shape of a stream, which is read in the background the first time. It
    // stays empty if that fails.
    std::shared_ptr<const Shape> of(const Key&);
    // Forgets all shapes and stops reading.
    void clear();
    // Whether nothing is left to read.
    bool settled() const;

Q_SIGNALS:
    void grown();

private:
    struct Job {
        Key key;
        std::shared_ptr<Shape> shape;
        std::stop_token stop;
        std::filesystem::path store;
        bool looked = false; // for a stored shape
    };
    void work(std::stop_token);

    mutable std::mutex mutex_;
    std::map<Key, std::shared_ptr<Shape>> shapes_;
    std::deque<Job> jobs_;
    std::stop_source stop_;
    std::condition_variable_any added_;
    bool busy_ = false;
    std::jthread thread_; // last, so that it stops first
};

} // namespace librestory
