#pragma once

// MIDI Transpose — shift incoming note pitches by a semitone offset.
//
// A minimal MIDI effect: it reads note-on/note-off messages from the
// input, shifts each attack by the configured offset, and releases the pitch
// it originally emitted. Attacks that would leave the MIDI pitch range are
// dropped with their matching releases. CC, pitch bend, program change and
// SysEx pass through unchanged. There is no creative DSP
// here — it is a transparent demonstration of Pulp's MIDI-effect contract
// (accepts_midi / produces_midi, the midi_in -> midi_out path in process()).

#include <pulp/format/processor.hpp>
#include <pulp/midi/held_pitch_transpose.hpp>
// Headless WASM DSP builds curate out core/view (canvas/Skia/text-shaping), so
// every editor reference below is gated on PULP_HEADLESS.
#if !PULP_HEADLESS
#include <pulp/view/view.hpp>
#endif

#include <algorithm>
#include <memory>

namespace pulp::examples::classic {

enum MidiTransposeParams : state::ParamID {
    kSemitones = 1,  // -24 .. +24
    kOctave    = 2,  // -3 .. +3 (added to the semitone shift, ×12)
};

// Defined out-of-line in midi_transpose_editor.hpp (included at the bottom of this file).
// Forward-declared so the editor the screenshot tests render is the same
// tree the host receives from create_view().
// Editor-only: excluded from headless WASM DSP builds (see PULP_HEADLESS).
#if !PULP_HEADLESS
std::unique_ptr<view::View> build_midi_transpose_editor(state::StateStore& store);
#endif

class MidiTransposeProcessor : public format::Processor {
public:
    // Hand the host our dark Ink & Signal editor; the framework owns the
    // returned tree and may call this once per attached editor window.
    // Editor-only: excluded from headless WASM DSP builds (see PULP_HEADLESS);
    // the base class's headless default then returns nullptr.
#if !PULP_HEADLESS
    std::unique_ptr<view::View> create_view() override { return build_midi_transpose_editor(state()); }
#endif

    format::PluginDescriptor descriptor() const override {
        return {
            .name = "MidiTranspose",
            .manufacturer = "Pulp Examples",
            .bundle_id = "com.pulp.examples.midi-transpose",
            .version = "0.1.0",
            .category = format::PluginCategory::MidiEffect,
            .input_buses = {},
            .output_buses = {},
            .accepts_midi = true,
            .produces_midi = true,
        };
    }

    void define_parameters(state::StateStore& store) override {
        store.add_parameter({
            .id = kSemitones,
            .name = "Semitones",
            .unit = "st",
            .range = {-24.0f, 24.0f, 0.0f, 1.0f},  // stepped, integer semitones
        });
        store.add_parameter({
            .id = kOctave,
            .name = "Octave",
            .unit = "oct",
            .range = {-3.0f, 3.0f, 0.0f, 1.0f},  // stepped, integer octaves
        });
    }

    void prepare(const format::PrepareContext&) override {}
    void release() override { transpose_.reset(); }
    void on_panic(format::PanicMode) override {
        // The host emits panic releases from its outgoing-note tracker.
        transpose_.reset();
    }

    void process(audio::BufferView<float>& output,
                 const audio::BufferView<const float>& input,
                 midi::MidiBuffer& midi_in,
                 midi::MidiBuffer& midi_out,
                 const format::ProcessContext& context) override {
        // Pure MIDI effect: pass audio through untouched (if any bus exists).
        for (std::size_t ch = 0;
             ch < output.num_channels() && ch < input.num_channels(); ++ch) {
            auto in = input.channel(ch);
            auto out = output.channel(ch);
            for (std::size_t i = 0; i < out.size(); ++i) out[i] = in[i];
        }

        // Total shift combines the semitone offset with whole-octave steps.
        const int offset = static_cast<int>(state().get_value(kSemitones))
                         + 12 * static_cast<int>(state().get_value(kOctave));

        if (context.reset_requested)
            transpose_.queue_releases();
        transpose_.process(midi_in, midi_out, offset);

        // SysEx and other sidecar payloads pass through verbatim.
        for (const auto& sx : midi_in.sysex()) {
            midi_out.add_sysex_copy(sx.data.data(), sx.data.size(),
                                    sx.sample_offset, sx.timestamp);
        }
    }

private:
    midi::HeldPitchTranspose<> transpose_;
};

inline std::unique_ptr<format::Processor> create_midi_transpose() {
    return std::make_unique<MidiTransposeProcessor>();
}

} // namespace pulp::examples::classic

// Pulls in the inline definition of build_midi_transpose_editor (declared above) so create_view()
// links in the plugin adapter and the headless tests alike. After the class so
// the editor header sees a complete definition; its re-include is a no-op.
// Editor-only: excluded from headless WASM DSP builds (see PULP_HEADLESS).
#if !PULP_HEADLESS
#include "midi_transpose_editor.hpp"
#endif
