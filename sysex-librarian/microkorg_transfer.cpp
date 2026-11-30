#include "microkorg_transfer.hpp"

#include <algorithm>
#include <iostream>
#include <memory>
#include <string>
#include <thread>

namespace librarian::microkorg {
namespace {

using Clock = std::chrono::steady_clock;
using Response = std::span<const std::uint8_t>;
using namespace std::chrono_literals;
constexpr std::uint8_t kAccepted = 0x23;
constexpr std::uint8_t kLoadError = 0x24;
constexpr std::uint8_t kFormatError = 0x26;

struct Reply {
    enum class State { waiting, copying, ready, lost, closed };
    static_assert(std::atomic<State>::is_always_lock_free);

    bool receive(Response body, bool complete) {
        const auto function = body[3];
        if (function != expected && function != kLoadError && function != kFormatError)
            return false;

        auto prior = State::waiting;
        if (!state.compare_exchange_strong(prior, State::copying, std::memory_order_relaxed)) {
            if (prior == State::copying)
                state.compare_exchange_strong(prior, State::lost, std::memory_order_release);
            return false;
        }

        received = Clock::now();
        if (!complete || body.size() > frame.size() - 2) {
            size = 0;
        } else {
            frame[0] = 0xF0;
            std::ranges::copy(body, frame.begin() + 1);
            frame[body.size() + 1] = 0xF7;
            size = body.size() + 2;
        }

        prior = State::copying;
        return state.compare_exchange_strong(prior, State::ready, std::memory_order_release);
    }

    std::atomic<State> state{State::waiting};
    std::uint8_t expected = 0;
    Clock::time_point received{};
    std::array<std::uint8_t, bank.packed_size() + 6> frame{};
    std::size_t size = 0;
};

struct Receiver {
    explicit Receiver(const Transfer& selection) : transfer(selection) {}

    void receive(Response wire) {
        const auto body = transfer.payload_only ? wire :
            (has_header(wire) ? wire.subspan(1, wire.size() - 2) : Response{});
        if (body.size() < 4 || body[0] != 0x42 || body[1] != (0x30 | transfer.channel) ||
            body[2] != 0x58)
            return;
        const auto function = body[3];
        if (function != edit.dump && function != bank.dump && function != kAccepted &&
            function != kLoadError && function != kFormatError)
            return;

        auto* active = current.load(std::memory_order_acquire);
        if (!active || !active->receive(body, transfer.payload_only || wire.back() == 0xF7))
            unexpected.store(true, std::memory_order_release);
    }

    const Transfer transfer;
    std::array<Reply, 3> slots;
    std::atomic<Reply*> current{nullptr};
    std::atomic<bool> unexpected{false};
};

bool exactly_one_online(const std::vector<pulp::midi::MidiPortInfo>& ports, std::string_view id) {
    if (id.empty() || id == "0")
        return false;
    const auto selected = std::ranges::find(ports, id, &pulp::midi::MidiPortInfo::id);
    return selected != ports.end() && selected->online &&
           std::ranges::count(ports, id, &pulp::midi::MidiPortInfo::id) == 1;
}

class Session {
  public:
    Session(const Transfer& transfer, const std::atomic<bool>& cancelled)
        : receiver_(std::make_shared<Receiver>(transfer)), cancelled_(cancelled) {}

    ~Session() {
        receiver_->current.store(nullptr, std::memory_order_release);
        if (input_)
            input_->close();
        if (output_)
            output_->close();
    }

    bool open() {
        auto system = pulp::midi::create_midi_system();
        const auto& config = receiver_->transfer;
        if (!system || !exactly_one_online(system->enumerate_inputs(), config.input_id) ||
            !exactly_one_online(system->enumerate_outputs(), config.output_id)) {
            std::cerr << "select one online, unambiguous MIDI input and output\n";
            return false;
        }
        system_ = std::move(system);
        input_ = system_->create_input();
        output_ = system_->create_output();
        if (!input_ || !output_)
            return false;
        input_->set_sysex_callback([receiver = receiver_](const std::vector<std::uint8_t>& bytes,
                                                         double) {
            receiver->receive(bytes);
        });
        if (!input_->open(std::string(config.input_id), {}) ||
            !output_->open(std::string(config.output_id))) {
            std::cerr << "could not open selected MIDI input or output\n";
            return false;
        }
        return true;
    }

    std::optional<Response> exchange(Response outbound, std::uint8_t expected, bool write) {
        while (Clock::now() < next_send_) {
            if (cancelled_.load(std::memory_order_relaxed) || unexpected_reply())
                break;
            std::this_thread::sleep_until(std::min(next_send_, Clock::now() + 5ms));
        }
        if (interrupted())
            return std::nullopt;
        if (!input_->is_open() || !output_->is_open()) {
            std::cerr << "selected MIDI port disconnected\n";
            return std::nullopt;
        }
        auto& reply = receiver_->slots[next_slot_++];
        reply.expected = expected;
        const auto deadline = Clock::now() + receiver_->transfer.timeout;
        receiver_->current.store(&reply, std::memory_order_release);
        if (interrupted()) {
            seal(reply);
            return std::nullopt;
        }
        if (!output_->send_sysex(outbound)) {
            seal(reply);
            std::cerr << "MIDI backend refused SysEx send\n";
            return std::nullopt;
        }
        if (write)
            std::cerr << "restore queued by MIDI backend; waiting for device acknowledgement\n";

        while (!cancelled_.load(std::memory_order_relaxed) && !unexpected_reply() &&
               Clock::now() < deadline) {
            const auto state = reply.state.load(std::memory_order_relaxed);
            if (state == Reply::State::ready || state == Reply::State::lost)
                break;
            if (!input_->is_open() || !output_->is_open())
                break;
            std::this_thread::sleep_until(std::min(deadline, Clock::now() + 5ms));
        }

        const auto result = seal(reply);
        if (result == Reply::State::lost) {
            std::cerr << "concurrent microKORG replies invalidated the transfer\n";
            return std::nullopt;
        }
        if (interrupted())
            return std::nullopt;
        if (result != Reply::State::ready || reply.received >= deadline) {
            std::cerr << (!input_->is_open() || !output_->is_open() ?
                              "selected MIDI port disconnected\n" : "timed out waiting for microKORG reply\n");
            return std::nullopt;
        }

        next_send_ = Clock::now() + 100ms;
        const auto bytes = Response(reply.frame).first(reply.size);
        if (!has_header(bytes) || !pulp::midi::is_valid_sysex_message(bytes)) {
            std::cerr << "received malformed microKORG reply\n";
            return std::nullopt;
        }
        if (bytes[4] != expected) {
            std::cerr << "microKORG rejected the request or load\n";
            return std::nullopt;
        }
        if (expected == kAccepted ? bytes.size() != 6 :
                                   !valid_dump(bytes, receiver_->transfer.profile)) {
            std::cerr << "received malformed microKORG reply\n";
            return std::nullopt;
        }
        return bytes;
    }

  private:
    bool unexpected_reply() const {
        return receiver_->unexpected.load(std::memory_order_acquire);
    }

    bool interrupted() const {
        if (cancelled_.load(std::memory_order_relaxed)) {
            std::cerr << "microKORG transfer cancelled\n";
            return true;
        }
        if (unexpected_reply()) {
            std::cerr << "unexpected microKORG reply invalidated the transfer\n";
            return true;
        }
        return false;
    }

    Reply::State seal(Reply& reply) {
        receiver_->current.store(nullptr, std::memory_order_release);
        return reply.state.exchange(Reply::State::closed, std::memory_order_acquire);
    }

    std::shared_ptr<Receiver> receiver_;
    const std::atomic<bool>& cancelled_;
    std::unique_ptr<pulp::midi::MidiSystem> system_;
    std::unique_ptr<pulp::midi::MidiInput> input_;
    std::unique_ptr<pulp::midi::MidiOutput> output_;
    std::size_t next_slot_ = 0;
    Clock::time_point next_send_ = Clock::time_point::min();
};

} // namespace

std::optional<std::vector<std::uint8_t>> backup(const Transfer& transfer,
                                                const std::atomic<bool>& cancelled) {
    Session session(transfer, cancelled);
    if (!session.open())
        return std::nullopt;
    const auto request = dump_request(transfer.profile, transfer.channel);
    const auto reply = session.exchange(request, transfer.profile.dump, false);
    if (!reply)
        return std::nullopt;
    return std::vector<std::uint8_t>(reply->begin(), reply->end());
}

int restore(const Transfer& transfer, std::vector<std::uint8_t> frame,
            const std::atomic<bool>& cancelled) {
    if (!valid_dump(frame, transfer.profile)) {
        std::cerr << "restore input does not match the chosen microKORG dump format\n";
        return 1;
    }
    frame[2] = static_cast<std::uint8_t>(0x30 | transfer.channel);
    Session session(transfer, cancelled);
    if (!session.open())
        return 1;
    const auto request = dump_request(transfer.profile, transfer.channel);
    const auto before = session.exchange(request, transfer.profile.dump, false);
    if (!before)
        return 1;
    if (std::ranges::equal(*before, frame)) {
        std::cout << "microKORG already matches; no restore sent\n";
        return std::cout.flush() ? 0 : 1;
    }
    if (!session.exchange(frame, kAccepted, true))
        return 1;
    std::cerr << "microKORG acknowledged the load; requesting readback\n";
    const auto readback = session.exchange(request, transfer.profile.dump, false);
    if (!readback)
        return 1;
    if (!std::ranges::equal(*readback, frame)) {
        std::cerr << "microKORG readback differs from the submitted dump\n";
        return 1;
    }
    std::cout << "microKORG verified by readback\n";
    return std::cout.flush() ? 0 : 1;
}

} // namespace librarian::microkorg
