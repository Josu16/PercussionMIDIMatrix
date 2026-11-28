#include <juce_audio_processors/juce_audio_processors.h>
#include "FilterCore.h"

class PercussionMatrix final : public juce::AudioProcessor
{
public:
    PercussionMatrix() : AudioProcessor(BusesProperties())
    {
        enabled = new juce::AudioParameterBool(
            juce::ParameterID{"filterEnabled", 1}, "Channel 9 exclusions", true);
        addParameter(enabled);
        setLatencySamples(0);
    }

    const juce::String getName() const override { return "Percussion MIDI Matrix"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return true; }
    bool isMidiEffect() const override { return true; }
    double getTailLengthSeconds() const override { return 0.0; }
    bool isBusesLayoutSupported(const BusesLayout& l) const override
    { return l.inputBuses.isEmpty() && l.outputBuses.isEmpty(); }
    void prepareToPlay(double, int) override { scratch.ensureSize(65536); }
    void releaseResources() override { scratch.clear(); }
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer& midi) override
    {
        if (midi.isEmpty() || !enabled->get()) return;

        bool hasExcluded = false;
        for (const auto event : midi)
            if (pmm::drop(event.data, event.numBytes, true)) {
                hasExcluded = true;
                break;
            }
        if (!hasExcluded) return;

        // Reuse the reserved buffer; do not construct MidiMessage objects.
        // The output can only shrink, so the original buffer has capacity.
        scratch.clear();
        for (const auto event : midi)
            if (!pmm::drop(event.data, event.numBytes, true))
                scratch.addEvent(event.data, event.numBytes, event.samplePosition);
        midi.clear();
        midi.addEvents(scratch, 0, -1, 0);
    }

    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override
    { return new juce::GenericAudioProcessorEditor(*this); }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& block) override
    {
        const std::uint8_t state[] = {1, std::uint8_t(enabled->get() ? 1 : 0)};
        block.replaceAll(state, sizeof(state));
    }
    void setStateInformation(const void* data, int size) override
    {
        if (data == nullptr || size != 2) return;
        const auto* state = static_cast<const std::uint8_t*>(data);
        if (state[0] == 1 && state[1] <= 1)
            enabled->setValueNotifyingHost(float(state[1]));
    }

private:
    juce::AudioParameterBool* enabled = nullptr;
    juce::MidiBuffer scratch;
};

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PercussionMatrix();
}
