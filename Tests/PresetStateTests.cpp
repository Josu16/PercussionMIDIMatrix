#include <juce_audio_processors/juce_audio_processors.h>
#include "../Source/MatrixCore.h"
#include <cstdlib>
#include <iostream>
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();
#define CHECK(x) do { if(!(x)) { std::cerr << "FAIL " << __LINE__ << ": " << #x << '\n'; return EXIT_FAILURE; } } while(false)

static juce::MemoryBlock fixture(int version=12) {
    juce::XmlElement root("PMM");
    root.setAttribute("version",version);
    root.setAttribute("enabled",true);
    auto* g=root.createNewChildElement("G");
    g->setAttribute("id",0);g->setAttribute("ch",8);g->setAttribute("name","Congas");g->setAttribute("on",false);
    if(version==12) {
        auto* rg=root.createNewChildElement("R");
        rg->setAttribute("id",0);rg->setAttribute("name","Layer");rg->setAttribute("on",false);
    }
    auto* n=root.createNewChildElement("N");
    n->setAttribute("ch",8);n->setAttribute("n",36);
    n->setAttribute("rule",juce::String::toHexString(juce::int64(pmm::pack(36,false,1))));
    n->setAttribute("velocity",int(pmm::packVelocity(15,40,110,true,true)));
    n->setAttribute("destinations",version==12?"36,98@1":"36,98");
    auto* blocked=root.createNewChildElement("N");
    blocked->setAttribute("ch",8);blocked->setAttribute("n",26);
    blocked->setAttribute("rule",juce::String::toHexString(juce::int64(pmm::pack(26,true,0))));
    juce::MemoryBlock out;
    juce::AudioProcessor::copyXmlToBinary(root,out);
    return out;
}
int main() {
    juce::ScopedJuceInitialiser_GUI gui;
    std::unique_ptr<juce::AudioProcessor> p(createPluginFilter());
    CHECK(p && p->getParameters().size()==65);
    std::unique_ptr<juce::AudioProcessorEditor> editor(p->createEditor());
    auto* group=dynamic_cast<juce::ComboBox*>(editor->findChildWithID("mute-group-selector"));
    auto* remap=dynamic_cast<juce::ComboBox*>(editor->findChildWithID("remap-group-selector"));
    auto* field=dynamic_cast<juce::TextEditor*>(editor->findChildWithID("remap-target"));
    auto* note=dynamic_cast<juce::TextButton*>(editor->findChildWithID("note-26"));
    auto* broadcaster=dynamic_cast<juce::ChangeBroadcaster*>(p.get());
    CHECK(group && remap && field && note && broadcaster);
    CHECK(!group->getItemText(0).contains("Congas"));
    auto data=fixture();
    p->setStateInformation(data.getData(),int(data.getSize()));
    broadcaster->dispatchPendingMessages();
    // No editing, closing or reopening the editor before this check.
    CHECK(group->getItemText(0).contains("Congas"));
    CHECK(remap->getItemText(0).contains("Layer"));
    CHECK(field->getText()=="36, 98@1");
    CHECK(note->findColour(juce::TextButton::buttonColourId)==juce::Colour(0xff923d3d));
    CHECK(p->getParameters()[1]->getValue()==0.0f);
    CHECK(p->getParameters()[33]->getValue()==0.0f);
    juce::MemoryBlock saved;
    p->getStateInformation(saved);
    std::unique_ptr<juce::AudioProcessor> q(createPluginFilter());
    q->setStateInformation(saved.getData(),int(saved.getSize()));
    std::unique_ptr<juce::AudioProcessorEditor> second(q->createEditor());
    auto* secondField=dynamic_cast<juce::TextEditor*>(second->findChildWithID("remap-target"));
    CHECK(secondField && secondField->getText()=="36, 98@1");
    CHECK(q->getParameters()[1]->getValue()==0.0f);
    CHECK(q->getParameters()[33]->getValue()==0.0f);
    q->prepareToPlay(48000.0,64);
    juce::AudioBuffer<float> audio(0,64);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(9,36,juce::uint8(80)),0);
    midi.addEvent(juce::MidiMessage::noteOff(9,36),1);
    q->processBlock(audio,midi);
    CHECK(midi.isEmpty());
    q->getParameters()[1]->setValueNotifyingHost(1.0f);
    midi.addEvent(juce::MidiMessage::noteOn(9,36,juce::uint8(80)),0);
    q->processBlock(audio,midi);
    CHECK(midi.getNumEvents()==1);
    CHECK((*midi.begin()).data[1]==36 && (*midi.begin()).data[2]==95);
    q->releaseResources();
    auto old=fixture(11);
    p->setStateInformation(old.getData(),int(old.getSize()));
    broadcaster->dispatchPendingMessages();
    CHECK(field->getText()=="36, 98");
    CHECK(!remap->getItemText(0).contains("Layer"));
    const uint8_t bad[]={2,5};
    p->setStateInformation(bad,2);
    broadcaster->dispatchPendingMessages();
    CHECK(field->getText()=="36, 98");
    std::cout << "PASS: open-editor preset reload, round trip, MIDI behavior, old schema and invalid state\n";
}
