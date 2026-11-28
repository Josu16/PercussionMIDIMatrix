#include <juce_audio_processors/juce_audio_processors.h>
#include "MatrixCore.h"
#include <mutex>

class MatrixEditor;
class PercussionMatrix final : public juce::AudioProcessor,
                               private juce::AudioProcessorParameter::Listener
{
public:
    PercussionMatrix() : AudioProcessor(BusesProperties())
    {
        enabled = new juce::AudioParameterBool(
            juce::ParameterID{"filterEnabled", 1}, "Matrix enabled", true);
        addParameter(enabled);
        for (unsigned i=0; i<pmm::Slots; ++i) {
            const auto id = juce::String(i+1);
            group[i] = new juce::AudioParameterBool(
                juce::ParameterID{"group"+id, 2}, "Group "+id, true);
            addParameter(group[i]);
            group[i]->addListener(this);
        }
        setLatencySamples(0);
    }
    ~PercussionMatrix() override {
        for (auto* p : group) p->removeListener(this);
    }
    const juce::String getName() const override { return "Percussion MIDI Matrix"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return true; }
    bool isMidiEffect() const override { return true; }
    double getTailLengthSeconds() const override { return 0.0; }
    bool isBusesLayoutSupported(const BusesLayout& l) const override
    { return l.inputBuses.isEmpty() && l.outputBuses.isEmpty(); }
    void prepareToPlay(double, int) override { scratch.ensureSize(65536); engine.reset(); }
    void releaseResources() override { scratch.clear(); engine.reset(); }
    void reset() override { engine.reset(); }
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer& midi) override
    {
        if (midi.isEmpty()) return;
        const bool on = enabled->get();
        const auto muted = rules.muted.load(std::memory_order_relaxed);
        bool changed = false;
        unsigned prior = 0;
        for (const auto event : midi) {
            const auto* b = event.data;
            pmm::Decision d{true, 0};
            bool isNote = false;
            if (event.numBytes == 3) {
                const unsigned status = b[0] & 0xf0u, ch = b[0] & 15u;
                if ((status == 0x90 || status == 0x80) && b[1] < 128) {
                    isNote = true;
                    d = engine.note(ch,b[1],status==0x90 && b[2]!=0,
                                    rules.get(ch,b[1]),muted,on);
                } else if (status == 0xb0 && (b[1]==120 || b[1]==123)) {
                    engine.resetChannel(ch);
                }
            }
            const bool altered = isNote && (!d.send || d.note != b[1]);
            if (altered && !changed) {
                changed = true;
                scratch.clear();
                unsigned remaining = prior;
                for (const auto prefix : midi) {
                    if (remaining == 0) break;
                    --remaining;
                    scratch.addEvent(prefix.data,prefix.numBytes,prefix.samplePosition);
                }
            }
            if (changed && d.send) {
                if (altered) {
                    const uint8_t mapped[] = {b[0],d.note,b[2]};
                    scratch.addEvent(mapped,3,event.samplePosition);
                } else {
                    scratch.addEvent(b,event.numBytes,event.samplePosition);
                }
            }
            ++prior;
        }
        if (changed) {
            midi.clear();
            midi.addEvents(scratch,0,-1,0);
        }
    }
    // Use the same history when host bypasses processing; mapping is off.
    void processBlockBypassed(juce::AudioBuffer<float>& audio, juce::MidiBuffer& midi) override
    {
        // Host bypass may skip this callback entirely. Do not rely on host
        // bypass for live muting; use Matrix enabled or group controls.
        juce::ignoreUnused(audio,midi);
        engine.reset();
    }

    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int,const juce::String&) override {}

    struct GroupInfo { juce::String name; int channel=-1; };
    GroupInfo info(unsigned slot) {
        const std::lock_guard<std::mutex> lock(meta);
        return infos[slot];
    }
    void assignGroup(unsigned slot, int ch, const juce::String& name) {
        const std::lock_guard<std::mutex> lock(meta);
        if (infos[slot].channel != ch) {
            for (unsigned c=0;c<pmm::Channels;++c)
                for (unsigned n=0;n<pmm::Notes;++n)
                    rules.set(c,n,rules.get(c,n) & ~(uint64_t(1) << (8+slot)));
        }
        infos[slot]={name.substring(0,64),ch};
    }
    void getStateInformation(juce::MemoryBlock& block) override {
        const std::lock_guard<std::mutex> lock(meta);
        juce::XmlElement root("PMM");
        root.setAttribute("version",4);
        root.setAttribute("enabled",enabled->get());
        for (unsigned i=0;i<pmm::Slots;++i) {
            auto* g=root.createNewChildElement("G");
            g->setAttribute("id",int(i));
            g->setAttribute("ch",infos[i].channel);
            g->setAttribute("name",infos[i].name);
            g->setAttribute("on",group[i]->get());
        }
        for (unsigned c=0;c<pmm::Channels;++c)
            for (unsigned n=0;n<pmm::Notes;++n) {
                const auto r=rules.get(c,n);
                if (r==pmm::pack(n,false,0)) continue;
                auto* x=root.createNewChildElement("N");
                x->setAttribute("ch",int(c)); x->setAttribute("n",int(n));
                x->setAttribute("rule",juce::String::toHexString(juce::int64(r)));
            }
        copyXmlToBinary(root,block);
    }
    void setStateInformation(const void* data,int size) override {
        if (data==nullptr) return;
        // Preserve v0.1 session compatibility.
        if (size==2) {
            const auto* b=static_cast<const uint8_t*>(data);
            if (b[0]==1 && b[1]<=1) {
                rules.defaults();
                enabled->setValueNotifyingHost(float(b[1]));
            }
            return;
        }
        auto root=getXmlFromBinary(data,size);
        if (!root || !root->hasTagName("PMM") || root->getIntAttribute("version")!=4) return;
        const std::lock_guard<std::mutex> lock(meta);
        for (unsigned c=0;c<pmm::Channels;++c)
            for (unsigned n=0;n<pmm::Notes;++n) rules.set(c,n,pmm::pack(n,false,0));
        for (unsigned i=0;i<pmm::Slots;++i) {
            infos[i]={}; group[i]->setValueNotifyingHost(1.0f);
        }
        for (auto* g : root->getChildIterator()) {
            if (!g->hasTagName("G")) continue;
            const int i=g->getIntAttribute("id",-1), ch=g->getIntAttribute("ch",-1);
            if (i<0 || i>=int(pmm::Slots) || ch< -1 || ch>=16) continue;
            infos[unsigned(i)]={g->getStringAttribute("name").substring(0,64),ch};
            group[unsigned(i)]->setValueNotifyingHost(g->getBoolAttribute("on",true)?1.0f:0.0f);
        }
        for (auto* x : root->getChildIterator()) {
            if (!x->hasTagName("N")) continue;
            const int c=x->getIntAttribute("ch",-1), n=x->getIntAttribute("n",-1);
            if (c<0 || c>=16 || n<0 || n>=128) continue;
            const uint64_t r=uint64_t(x->getStringAttribute("rule").getHexValue64());
            uint32_t mask=pmm::groups(r);
            for (unsigned i=0;i<pmm::Slots;++i)
                if (infos[i].channel!=c) mask &= ~(uint32_t(1)<<i);
            rules.set(unsigned(c),unsigned(n),pmm::pack(pmm::dest(r),pmm::blocked(r),mask));
        }
        enabled->setValueNotifyingHost(root->getBoolAttribute("enabled",true)?1.0f:0.0f);
    }
    pmm::Rules rules;
    juce::AudioParameterBool* enabled=nullptr;
    std::array<juce::AudioParameterBool*,pmm::Slots> group{};
private:
    void parameterValueChanged(int index,float value) override {
        // Index zero is the master. Group indexes are stable and contiguous.
        if (index<1 || index>int(pmm::Slots)) return;
        const auto bit=uint32_t(1) << unsigned(index-1);
        if (value>=0.5f) rules.muted.fetch_and(~bit,std::memory_order_relaxed);
        else rules.muted.fetch_or(bit,std::memory_order_relaxed);
    }
    void parameterGestureChanged(int,bool) override {}
    pmm::Engine engine;
    juce::MidiBuffer scratch;
    std::mutex meta;
    std::array<GroupInfo,pmm::Slots> infos{};
};

class MatrixEditor final : public juce::AudioProcessorEditor
{
public:
    explicit MatrixEditor(PercussionMatrix& owner) : AudioProcessorEditor(owner), p(owner)
    {
        setSize(680,590);
        addAndMakeVisible(title); title.setText("PERCUSSION MIDI MATRIX  /  0.4.0",juce::dontSendNotification);
        title.setFont(juce::Font(juce::FontOptions(20.0f,juce::Font::bold)));
        addAndMakeVisible(channel);
        for (int i=1;i<=16;++i) channel.addItem("Channel "+juce::String(i),i);
        channel.setSelectedId(9);
        channel.onChange=[this]{ refresh(); };
        addAndMakeVisible(master); master.setButtonText("Matrix enabled");
        masterAttach=std::make_unique<juce::ButtonParameterAttachment>(*p.enabled,master,nullptr);
        addAndMakeVisible(mode);
        mode.addItem("Block / allow",1); mode.addItem("Group membership",2); mode.addItem("Remap select",3);
        mode.setSelectedId(1); mode.onChange=[this]{refresh();};
        addAndMakeVisible(slot);
        for(int i=1;i<=int(pmm::Slots);++i) slot.addItem("Group "+juce::String(i),i);
        slot.setSelectedId(1); slot.onChange=[this]{refresh();};
        addAndMakeVisible(name); name.setTextToShowWhenEmpty("Group name",juce::Colours::grey);
        addAndMakeVisible(create); create.setButtonText("Assign group");
        create.onClick=[this]{
            const auto g=p.info(gid());
            if (g.channel<0 || g.channel==int(ch())) {
                p.assignGroup(gid(),int(ch()),name.getText().isEmpty() ? "Group "+juce::String(gid()+1) : name.getText());
                refresh();
            }
        };
        addAndMakeVisible(remove); remove.setButtonText("Delete group");
        remove.onClick=[this]{p.assignGroup(gid(),-1,{});refresh();};
        addAndMakeVisible(groupOn); groupOn.setButtonText("Group enabled");
        addAndMakeVisible(all); all.setButtonText("Allow all");
        all.onClick=[this]{ for(unsigned n=0;n<128;++n) p.rules.set(ch(),n,p.rules.get(ch(),n)&~uint64_t(pmm::Block)); refresh(); };
        addAndMakeVisible(none); none.setButtonText("Block all");
        none.onClick=[this]{ for(unsigned n=0;n<128;++n) p.rules.set(ch(),n,p.rules.get(ch(),n)|pmm::Block); refresh(); };
        addAndMakeVisible(target); target.setRange(0,127,1);
        target.setSliderStyle(juce::Slider::LinearHorizontal);
        target.setTextBoxStyle(juce::Slider::TextBoxRight,false,60,24);
        addAndMakeVisible(apply); apply.setButtonText("Apply remap");
        apply.onClick=[this]{
            const auto r=p.rules.get(ch(),selected);
            p.rules.set(ch(),selected,pmm::pack(unsigned(target.getValue()),pmm::blocked(r),pmm::groups(r)));
            refresh();
        };
        addAndMakeVisible(clear); clear.setButtonText("Remove remap");
        clear.onClick=[this]{
            const auto r=p.rules.get(ch(),selected);
            p.rules.set(ch(),selected,pmm::pack(selected,pmm::blocked(r),pmm::groups(r)));
            refresh();
        };
        addAndMakeVisible(detail);
        for(unsigned n=0;n<128;++n) {
            addAndMakeVisible(notes[n]);
            notes[n].onClick=[this,n]{
                auto r=p.rules.get(ch(),n);
                if (mode.getSelectedId()==1) p.rules.set(ch(),n,r^pmm::Block);
                if (mode.getSelectedId()==2 && p.info(gid()).channel==int(ch()))
                    p.rules.set(ch(),n,r^(uint64_t(1)<<(8+gid())));
                selected=n; refresh();
            };
        }
        refresh();
    }
    void paint(juce::Graphics& g) override { g.fillAll(juce::Colour(0xff20262c)); }
    void resized() override {
        auto a=getLocalBounds().reduced(14);
        title.setBounds(a.removeFromTop(32));
        auto row=a.removeFromTop(34); channel.setBounds(row.removeFromLeft(125).reduced(2));
        master.setBounds(row.removeFromLeft(160).reduced(2)); mode.setBounds(row.removeFromLeft(180).reduced(2));
        row=a.removeFromTop(34); slot.setBounds(row.removeFromLeft(100).reduced(2));
        name.setBounds(row.removeFromLeft(140).reduced(2)); create.setBounds(row.removeFromLeft(105).reduced(2));
        remove.setBounds(row.removeFromLeft(100).reduced(2)); groupOn.setBounds(row.reduced(2));
        row=a.removeFromTop(30); all.setBounds(row.removeFromLeft(100).reduced(2));
        none.setBounds(row.removeFromLeft(100).reduced(2)); detail.setBounds(row.reduced(2));
        const int w=a.getWidth()/16, h=42;
        for(unsigned n=0;n<128;++n)
            notes[n].setBounds(a.getX()+int(n%16)*w,a.getY()+int(n/16)*h,w,h);
        a.removeFromTop(h*8+8);
        row=a.removeFromTop(36); target.setBounds(row.removeFromLeft(290).reduced(2));
        apply.setBounds(row.removeFromLeft(135).reduced(2)); clear.setBounds(row.removeFromLeft(135).reduced(2));
    }
private:
    unsigned ch() const { return unsigned(channel.getSelectedId()-1); }
    unsigned gid() const { return unsigned(slot.getSelectedId()-1); }
    void refresh() {
        const auto g=p.info(gid());
        name.setText(g.name,false);
        create.setEnabled(g.channel<0 || g.channel==int(ch()));
        remove.setEnabled(g.channel>=0);
        if (attached!=int(gid())) {
            groupAttach.reset();
            groupAttach=std::make_unique<juce::ButtonParameterAttachment>(*p.group[gid()],groupOn,nullptr);
            attached=int(gid());
        }
        groupOn.setEnabled(g.channel>=0);
        for(unsigned n=0;n<128;++n) {
            const auto r=p.rules.get(ch(),n);
            const bool member=(pmm::groups(r)&(uint32_t(1)<<gid()))!=0;
            auto label=juce::String(n);
            if(pmm::dest(r)!=n) label+=">"+juce::String(pmm::dest(r));
            notes[n].setButtonText(label);
            const auto colour=mode.getSelectedId()==2
                ? (member?juce::Colour(0xff327cad):juce::Colour(0xff394149))
                : (pmm::blocked(r)?juce::Colour(0xff923d3d):juce::Colour(0xff28674d));
            notes[n].setColour(juce::TextButton::buttonColourId,colour);
            notes[n].setColour(juce::TextButton::textColourOffId,juce::Colours::white);
            notes[n].setTooltip("Note "+juce::String(n));
        }
        const auto r=p.rules.get(ch(),selected);
        detail.setText("Note "+juce::String(selected)+"  ->  "+juce::String(pmm::dest(r))
                       +(g.channel>=0?"   | Group CH "+juce::String(g.channel+1):"   | Empty group"),
                       juce::dontSendNotification);
        target.setValue(pmm::dest(r),juce::dontSendNotification);
    }
    PercussionMatrix& p;
    juce::Label title,detail;
    juce::ComboBox channel,mode,slot;
    juce::TextEditor name;
    juce::ToggleButton master,groupOn;
    juce::TextButton create,remove,all,none,apply,clear;
    juce::Slider target;
    std::array<juce::TextButton,128> notes;
    std::unique_ptr<juce::ButtonParameterAttachment> masterAttach,groupAttach;
    unsigned selected=36;
    int attached=-1;
};
juce::AudioProcessorEditor* PercussionMatrix::createEditor() { return new MatrixEditor(*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new PercussionMatrix(); }
