#include <pulp/midi/device.hpp>
#include <pulp/midi/sysex_dump.hpp>

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <semaphore>
#include <thread>
#include <utility>

namespace pulp::midi {
namespace {

std::vector<std::uint8_t> delivery(std::vector<std::uint8_t> payload) {
#if defined(PULP_SYSEX_FIXTURE_FRAMED)
    payload.insert(payload.begin(), 0xF0);
    payload.push_back(0xF7);
#endif
    return payload;
}

struct MicrokorgPeer {
    MidiSysexCallback receive;
};

class FixtureInput final : public MidiInput {
  public:
    FixtureInput(MidiSysexCallback& late_callback, MicrokorgPeer& peer)
        : late_callback_(late_callback), peer_(peer) {}

    ~FixtureInput() override {
        if (callback_)
            std::abort();
    }

    void set_sysex_callback(MidiSysexCallback callback) override {
        callback_ = std::move(callback);
    }

    bool open(const std::string& id, MidiInputCallback) override {
        if (id == "open-failure")
            return false;
        open_ = id != "disconnected";
        if (id == "mk-input") {
            peer_.receive = callback_;
            return true;
        }
        if (id == "selected") {
            worker_ = std::thread([this] {
                after_open_.acquire();
                callback_(delivery({0x7D, 0x00, 0x7F}), 0);
                callback_(delivery({0x7E, 0x23}), 0);
            });
            return true;
        }
        if (id == "slow-open")
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (id == "cancelled" || id == "batch-disconnect") {
            callback_(delivery({0x7D}), 0);
            if (id == "cancelled")
                std::raise(SIGINT);
            else
                open_ = false;
            return true;
        }
        if (id == "file-overflow") {
            const auto limits = SysexDumpLimits{};
            const auto frame = delivery(std::vector<std::uint8_t>(limits.max_frame_bytes - 2, 1));
            for (std::size_t i = 0; i <= limits.max_file_bytes / limits.max_frame_bytes; ++i)
                callback_(frame, 0);
            return true;
        }
        if (id == "empty" || id == "slow-open") {
            callback_(delivery({}), 0);
        } else if (id == "maximum" || id == "overflow") {
            const auto bytes = SysexDumpLimits{}.max_frame_bytes - 2 + (id == "overflow");
            callback_(delivery(std::vector<std::uint8_t>(bytes, 0x01)), 0);
        } else if (id == "malformed") {
            callback_(delivery({0x41, 0x90}), 0);
        } else if (id == "two-frames") {
            callback_({0xF0, 0x41, 0xF7, 0xF0, 0x42, 0xF7}, 0);
        } else if (id == "partial") {
            callback_({0xF0, 0x41}, 0);
        } else {
            return true;
        }
        callback_(delivery({0x7E, 0x23}), 0);
        return true;
    }

    void close() override {
        open_ = false;
        peer_.receive = {};
        if (worker_.joinable()) {
            allow_delivery();
            worker_.join();
        }
        late_callback_ = std::exchange(callback_, {});
        late_callback_(delivery({0x42}), 0);
    }

    bool is_open() const override {
        allow_delivery();
        return open_;
    }

  private:
    void allow_delivery() const {
        if (!observed_open_) {
            observed_open_ = true;
            after_open_.release();
        }
    }

    MidiSysexCallback& late_callback_;
    MicrokorgPeer& peer_;
    MidiSysexCallback callback_;
    std::thread worker_;
    mutable std::binary_semaphore after_open_{0};
    mutable bool observed_open_ = false;
    bool open_ = false;
};

class FixtureOutput final : public MidiOutput {
  public:
    explicit FixtureOutput(MicrokorgPeer& peer) : peer_(peer) {}

    bool open(const std::string& id) override {
        mode_ = id;
        return open_ = true;
    }
    void close() override { open_ = false; }
    bool is_open() const override {
        if (mode_ == "mk-cancel-before-submit" && calls_ == 1 &&
            std::chrono::steady_clock::now() - last_ >= std::chrono::milliseconds(95))
            std::raise(SIGINT);
        if (mode_ == "mk-unsolicited" && calls_ == 1 &&
            std::chrono::steady_clock::now() - last_ >= std::chrono::milliseconds(95))
            peer_.receive(delivery(stored_), 0);
        return open_;
    }
    void send(const MidiEvent&) override { std::abort(); }

    bool send_sysex(std::span<const std::uint8_t> frame) override {
        const auto now = std::chrono::steady_clock::now();
        if (calls_++ != 0 && now - last_ < std::chrono::milliseconds(95))
            std::abort();
        last_ = now;
        if (frame.size() < 6 || frame[0] != 0xF0 || frame[1] != 0x42 ||
            frame[2] != 0x34 || frame[3] != 0x58 || frame.back() != 0xF7)
            std::abort();

        if (mode_ == "mk-refuse")
            return false;
        if (mode_ == "mk-disconnect") {
            open_ = false;
            return true;
        }
        if (frame[4] == 0x10 || frame[4] == 0x1C) {
            if (frame.size() != 6)
                std::abort();
            if (mode_ == "mk-wrong-channel") {
                peer_.receive(delivery({0x42, 0x35, 0x58, 0x24}), 0);
                return true;
            }
            if (stored_.empty()) {
                const bool bank = frame[4] == 0x1C;
                stored_ = {0x42, 0x34, 0x58, static_cast<std::uint8_t>(bank ? 0x4C : 0x40)};
                stored_.resize(4 + (bank ? 37157 : 291));
                stored_[5] = 0x11;
            }
            auto reply = mode_ == "mk-stale-readback" && calls_ == 3 ? previous_ : stored_;
            if (mode_ == "mk-different" && calls_ == 3)
                reply[5] ^= 1;
            peer_.receive(delivery(std::move(reply)), 0);
            return true;
        }
        if (calls_ != 2 || (frame[4] != 0x40 && frame[4] != 0x4C) ||
            frame.size() != (frame[4] == 0x40 ? 297u : 37163u) || frame[4] != stored_[3])
            std::abort();
        if (mode_ == "mk-cancel-before-submit" || mode_ == "mk-unsolicited")
            std::abort();
        if (mode_ == "mk-cancel") {
            std::raise(SIGINT);
            return true;
        }
        if (mode_ == "mk-write-ack") {
            peer_.receive(delivery({0x42, 0x34, 0x58, 0x21}), 0);
            return true;
        }
        if (mode_ == "mk-error") {
            peer_.receive(delivery({0x42, 0x34, 0x58, 0x24}), 0);
            return true;
        }
        if (mode_ == "mk-malformed-ack") {
            peer_.receive(delivery({0x42, 0x34, 0x58, 0x23, 0x01}), 0);
            return true;
        }
        if (mode_ == "mk-stale-readback")
            previous_ = stored_;
        stored_.assign(frame.begin() + 1, frame.end() - 1);
        peer_.receive(delivery({0x42, 0x34, 0x58, 0x23}), 0);
        return true;
    }

  private:
    MicrokorgPeer& peer_;
    bool open_ = false;
    std::string mode_;
    unsigned calls_ = 0;
    std::chrono::steady_clock::time_point last_{};
    std::vector<std::uint8_t> stored_;
    std::vector<std::uint8_t> previous_;
};

class FixtureSystem final : public MidiSystem {
  public:
    ~FixtureSystem() override {
        if (late_callback_)
            late_callback_(delivery({0x43}), 0);
    }

    std::vector<MidiPortInfo> enumerate_inputs() override {
        std::vector<MidiPortInfo> ports;
        for (const auto* id : {"selected", "empty", "slow-open", "maximum", "overflow", "malformed",
                               "two-frames", "partial", "disconnected", "silent", "open-failure",
                               "offline", "0", "duplicate", "duplicate", "stale", "stale",
                               "cancelled", "batch-disconnect", "file-overflow", "mk-input"}) {
            MidiPortInfo port;
            port.id = id;
            port.online = port.id != "offline" && port.id != "stale";
            ports.push_back(std::move(port));
        }
        return ports;
    }

    std::vector<MidiPortInfo> enumerate_outputs() override {
        std::vector<MidiPortInfo> ports;
        for (const auto* id : {"mk-good", "mk-refuse", "mk-disconnect", "mk-wrong-channel",
                               "mk-different", "mk-cancel", "mk-cancel-before-submit",
                               "mk-write-ack", "mk-error",
                               "mk-malformed-ack", "mk-unsolicited", "mk-stale-readback",
                               "duplicate", "duplicate", "0"}) {
            MidiPortInfo port;
            port.id = id;
            ports.push_back(std::move(port));
        }
        return ports;
    }
    std::unique_ptr<MidiInput> create_input() override {
        return std::make_unique<FixtureInput>(late_callback_, peer_);
    }
    std::unique_ptr<MidiOutput> create_output() override {
        return std::make_unique<FixtureOutput>(peer_);
    }

  private:
    MidiSysexCallback late_callback_;
    MicrokorgPeer peer_;
};

} // namespace

std::unique_ptr<MidiSystem> create_midi_system() {
    return std::make_unique<FixtureSystem>();
}

} // namespace pulp::midi
