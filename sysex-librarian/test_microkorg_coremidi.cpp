#include <CoreMIDI/CoreMIDI.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace {

class Peer {
  public:
    MIDIEndpointRef source{};
    std::atomic<unsigned> requests{0};
    std::atomic<unsigned> loads{0};
    std::atomic<bool> failed{false};

    void receive(const MIDIPacketList& list) {
        const MIDIPacket* packet = &list.packet[0];
        for (UInt32 i = 0; i < list.numPackets; ++i, packet = MIDIPacketNext(packet)) {
            const auto* data = reinterpret_cast<const std::uint8_t*>(packet) +
                               offsetof(MIDIPacket, data);
            for (const auto byte : std::span(data, packet->length)) {
                if (pending_.size() == 37163) {
                    failed = true;
                    return;
                }
                pending_.push_back(byte);
                if (byte == 0xF7) {
                    handle();
                    pending_.clear();
                }
            }
        }
    }

  private:
    void handle() {
        if (pending_.size() < 6 || pending_[0] != 0xF0 || pending_[1] != 0x42 ||
            pending_[2] != 0x34 || pending_[3] != 0x58) {
            failed = true;
            return;
        }
        const auto function = pending_[4];
        if (pending_.size() == 6 && (function == 0x10 || function == 0x1C)) {
            auto& stored = function == 0x10 ? edit_ : bank_;
            if (stored.empty()) {
                stored.resize(function == 0x10 ? 291 + 4 : 37157 + 4);
                stored[0] = 0x42;
                stored[1] = 0x34;
                stored[2] = 0x58;
                stored[3] = function == 0x10 ? 0x40 : 0x4C;
                stored[5] = 0x11;
            }
            ++requests;
            emit(stored);
            return;
        }
        if ((function == 0x40 && pending_.size() == 297) ||
            (function == 0x4C && pending_.size() == 37163)) {
            auto& stored = function == 0x40 ? edit_ : bank_;
            stored.assign(pending_.begin() + 1, pending_.end() - 1);
            ++loads;
            constexpr std::array<std::uint8_t, 4> ack{0x42, 0x34, 0x58, 0x23};
            emit(ack);
            return;
        }
        failed = true;
    }

    void emit(std::span<const std::uint8_t> payload) {
        std::vector<UInt32> words;
        for (std::size_t offset = 0; offset < payload.size(); offset += 6) {
            const auto count = std::min<std::size_t>(6, payload.size() - offset);
            const bool first = offset == 0;
            const bool last = count == payload.size() - offset;
            const UInt32 form = first ? (last ? 0u : 1u) : (last ? 3u : 2u);
            UInt32 upper = 0x30000000 | (form << 20) | (static_cast<UInt32>(count) << 16);
            UInt32 lower = 0;
            for (std::size_t i = 0; i < count; ++i) {
                const auto byte = static_cast<UInt32>(payload[offset + i]);
                if (i < 2)
                    upper |= byte << (8 * (1 - i));
                else
                    lower |= byte << (8 * (5 - i));
            }
            words.push_back(upper);
            words.push_back(lower);
        }
        for (std::size_t offset = 0; offset < words.size(); offset += 64) {
            MIDIEventList list;
            auto* packet = MIDIEventListInit(&list, kMIDIProtocol_1_0);
            const auto count = std::min<std::size_t>(64, words.size() - offset);
            if (!MIDIEventListAdd(&list, sizeof(list), packet, 0, static_cast<UInt32>(count),
                                  words.data() + offset) ||
                MIDIReceivedEventList(source, &list) != noErr) {
                failed = true;
                return;
            }
        }
    }

    std::vector<std::uint8_t> pending_, edit_, bank_;
};

} // namespace

int main() {
    MIDIClientRef client{};
    if (MIDIClientCreate(CFSTR("Pulp librarian virtual peer"), nullptr, nullptr, &client) != noErr)
        return 2;
    const auto peer = std::make_shared<Peer>();
    MIDIEndpointRef destination{};
    SInt32 source_id{}, destination_id{};
    if (MIDISourceCreateWithProtocol(client, CFSTR("Pulp librarian reply source"),
                                     kMIDIProtocol_1_0, &peer->source) != noErr ||
        MIDIDestinationCreateWithBlock(client, CFSTR("Pulp librarian request destination"),
                                       &destination, ^(const MIDIPacketList* packets, void*) {
                                           peer->receive(*packets);
                                       }) != noErr ||
        MIDIObjectGetIntegerProperty(peer->source, kMIDIPropertyUniqueID, &source_id) != noErr ||
        MIDIObjectGetIntegerProperty(destination, kMIDIPropertyUniqueID, &destination_id) != noErr ||
        source_id == 0 || destination_id == 0 || source_id == destination_id) {
        MIDIClientDispose(client);
        return 3;
    }
    std::cout << source_id << ' ' << destination_id << std::endl;
    std::string command;
    std::getline(std::cin, command);
    MIDIEndpointDispose(destination);
    MIDIEndpointDispose(peer->source);
    MIDIClientDispose(client);
    std::cout << peer->requests << ' ' << peer->loads << std::endl;
    return peer->failed ? 4 : 0;
}
