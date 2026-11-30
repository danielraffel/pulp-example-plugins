#include <catch2/catch_test_macros.hpp>

#include "midi_transpose.hpp"

#include <pulp/format/headless.hpp>
#include <pulp/format/validation_assertions.hpp>

#include <algorithm>

using namespace pulp;
using pulp::examples::classic::create_midi_transpose;
using pulp::examples::classic::kSemitones;
namespace v = pulp::format::validation;

namespace {

// Run one empty audio block carrying midi_in, return the produced midi_out.
midi::MidiBuffer run(format::HeadlessHost& host, midi::MidiBuffer in) {
    audio::Buffer<float> a(2, 64), b(2, 64);
    const float* ip[2] = {a.channel(0).data(), a.channel(1).data()};
    audio::BufferView<const float> iv(ip, 2, 64);
    auto ov = b.view();
    midi::MidiBuffer out;
    host.process(ov, iv, in, out, format::ProcessContext{});
    return out;
}

} // namespace

TEST_CASE("MidiTranspose descriptor declares MIDI in/out", "[midi-transpose]") {
    format::HeadlessHost host(create_midi_transpose);
    auto d = host.descriptor();
    REQUIRE(d.category == format::PluginCategory::MidiEffect);
    REQUIRE(d.accepts_midi);
    REQUIRE(d.produces_midi);
}

TEST_CASE("MidiTranspose shifts notes by the offset", "[midi-transpose]") {
    format::HeadlessHost host(create_midi_transpose);
    host.prepare(48000.0, 64);
    host.state().set_value(kSemitones, 7.0f); // up a fifth

    midi::MidiBuffer in;
    in.add(midi::MidiEvent::note_on(0, 60, 100));
    in.add(midi::MidiEvent::note_off(0, 60, 0));
    auto out = run(host, in);

    midi::MidiBuffer expected;
    expected.add(midi::MidiEvent::note_on(0, 67, 100));
    expected.add(midi::MidiEvent::note_off(0, 67, 0));
    REQUIRE(v::check_midi_events_equal(expected, out).ok);
}

TEST_CASE("MidiTranspose zero offset is identity (notes + CC + sysex)",
          "[midi-transpose]") {
    format::HeadlessHost host(create_midi_transpose);
    host.prepare(48000.0, 64);
    host.state().set_value(kSemitones, 0.0f);

    midi::MidiBuffer in;
    in.add(midi::MidiEvent::note_on(0, 60, 100));
    in.add(midi::MidiEvent::cc(0, 7, 64));
    in.add_sysex({0xF0, 0x7D, 0x01, 0xF7}, 0);
    auto out = run(host, in);

    REQUIRE(v::check_midi_events_equal(in, out).ok);
}

TEST_CASE("MidiTranspose suppresses releases for dropped attacks",
          "[midi-transpose]") {
    format::HeadlessHost host(create_midi_transpose);
    host.prepare(48000.0, 64);
    host.state().set_value(kSemitones, 24.0f);

    midi::MidiBuffer in;
    in.add(midi::MidiEvent::note_on(0, 120, 100)); // 120 + 24 = 144 > 127
    in.add(midi::MidiEvent::note_on(0, 60, 100));  // 60 + 24 = 84, kept
    auto out = run(host, in);

    REQUIRE(out.size() == 1);
    REQUIRE(out[0].note() == 84);

    host.state().set_value(kSemitones, 0.0f);
    midi::MidiBuffer releases;
    releases.add(midi::MidiEvent::note_off(0, 120, 11));
    releases.add(midi::MidiEvent::note_off(0, 60, 17));
    const auto released = run(host, releases);
    REQUIRE(released.size() == 1);
    CHECK(released[0].is_note_off());
    CHECK(released[0].note() == 84);
    CHECK(released[0].velocity() == 17);
}

TEST_CASE("MidiTranspose passes CC and pitch bend through unchanged",
          "[midi-transpose]") {
    format::HeadlessHost host(create_midi_transpose);
    host.prepare(48000.0, 64);
    host.state().set_value(kSemitones, 5.0f);

    midi::MidiBuffer in;
    in.add(midi::MidiEvent::cc(0, 1, 90));
    in.add(midi::MidiEvent::pitch_bend(0, 10000));
    auto out = run(host, in);
    REQUIRE(v::check_midi_events_equal(in, out).ok);
}

TEST_CASE("MidiTranspose releases the held pitch after automation", "[midi-transpose]") {
    format::HeadlessHost host(create_midi_transpose);
    host.prepare(48000.0, 64);
    host.state().set_value(kSemitones, 7.0f);

    midi::MidiBuffer attack;
    attack.add(midi::MidiEvent::note_on(2, 60, 101));
    const auto sounded = run(host, attack);
    REQUIRE(sounded.size() == 1);
    REQUIRE(int(sounded[0].note()) == 67);

    host.state().set_value(kSemitones, 12.0f);
    midi::MidiBuffer release;
    auto off = midi::MidiEvent::note_off(2, 60, 17);
    off.sample_offset = 23;
    release.add(off);
    const auto released = run(host, release);
    REQUIRE(released.size() == 1);
    CHECK(released[0].is_note_off());
    CHECK(released[0].channel() == 2);
    CHECK(released[0].velocity() == 17);
    CHECK(released[0].sample_offset == 23);
    CHECK(int(released[0].note()) == int(sounded[0].note()));
}

TEST_CASE("MidiTranspose retires pre-panic pitch ownership", "[midi-transpose]") {
    format::HeadlessHost host(create_midi_transpose);
    host.prepare(48000.0, 64);
    host.state().set_value(kSemitones, 7.0f);
    midi::MidiBuffer attack;
    attack.add(midi::MidiEvent::note_on(2, 60, 101));
    const auto sounded = run(host, attack);
    REQUIRE(sounded.size() == 1);
    REQUIRE(sounded[0].note() == 67);

    REQUIRE(host.processor() != nullptr);
    host.processor()->request_panic();
    const auto panic = run(host, {});
    REQUIRE(std::ranges::any_of(panic, [](const midi::MidiEvent& e) {
        return e.is_note_off() && e.channel() == 2 && e.note() == 67;
    }));

    host.state().set_value(kSemitones, 12.0f);
    const auto fresh = run(host, attack);
    REQUIRE(fresh.size() == 1);
    REQUIRE(fresh[0].note() == 72);
    midi::MidiBuffer release;
    release.add(midi::MidiEvent::note_off(2, 60, 17));
    const auto released = run(host, release);
    REQUIRE(released.size() == 1);
    CHECK(released[0].note() == 72);
}
