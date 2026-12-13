#include <juce_audio_processors/juce_audio_processors.h>
#include "MatrixCore.h"
#include "EditorSelection.h"
#include <mutex>

class MatrixEditor;
class PercussionMatrix final : public juce::AudioProcessor,
                               private juce::AudioProcessorParameter::Listener,
                               public juce::ChangeBroadcaster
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
        for (unsigned i=0; i<pmm::Slots; ++i) {
            const auto id=juce::String(i+1);
            remapGroup[i]=new juce::AudioParameterBool(
                juce::ParameterID{"remapGroup"+id,3}, "Remap Group "+id, true);
            addParameter(remapGroup[i]);
            remapGroup[i]->addListener(this);
        }
        setLatencySamples(0);
    }
    ~PercussionMatrix() override {
        for (auto* p : group) p->removeListener(this);
        for (auto* p : remapGroup) p->removeListener(this);
    }
    const juce::String getName() const override { return "Percussion MIDI Matrix"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return true; }
    bool isMidiEffect() const override { return true; }
    double getTailLengthSeconds() const override { return 0.0; }
    bool isBusesLayoutSupported(const BusesLayout& l) const override
    { return l.inputBuses.isEmpty() && l.outputBuses.isEmpty(); }
    void prepareToPlay(double, int) override { scratch.ensureSize(524288); engine.reset(); }
    void releaseResources() override { scratch.clear(); engine.reset(); }
    void reset() override { engine.reset(); }
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer& midi) override
    {
        if (midi.isEmpty()) return;
        const bool on = enabled->get();
        const auto muted = rules.muted.load(std::memory_order_relaxed);
        const auto remapMuted = rules.remapMuted.load(std::memory_order_relaxed);
        bool changed = false;
        unsigned prior = 0;
        for (const auto event : midi) {
            const auto* b = event.data;
            pmm::Destinations outputs=0;
            bool isNote = false;
            uint8_t velocity = 0;
            if (event.numBytes == 3) {
                const unsigned status = b[0] & 0xf0u, ch = b[0] & 15u;
                if ((status == 0x90 || status == 0x80) && b[1] < 128) {
                    isNote = true;
                    const auto rule = rules.get(ch,b[1]);
                    const bool attack = status==0x90 && b[2]!=0;
                    pmm::Destinations mapping=0;
                    if(attack) {
                        if(!on) mapping=pmm::single(b[1]);
                        else if(!pmm::isBlocked(rule,muted)) {
                            const auto i=pmm::index(ch,b[1]);
                            mapping=rules.mappings[i].load(std::memory_order_relaxed);
                            if(!mapping) mapping=pmm::single(pmm::dest(rule));
                            else if(remapMuted)
                                mapping=pmm::gatedDestinations(b[1],mapping,
                                    rules.routeGates[i].load(std::memory_order_relaxed),remapMuted);
                        }
                    }
                    outputs=engine.noteResolved(ch,b[1],attack,mapping);
                    velocity = b[2];
                    if (attack && on && outputs)
                        velocity = pmm::transformVelocity(velocity,pmm::velocitySettings(rule));
                } else if (status == 0xb0 && (b[1]==120 || b[1]==123)) {
                    engine.resetChannel(ch);
                }
            }
            const bool altered = isNote && (outputs != pmm::single(b[1]) || velocity != b[2]);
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
            if (changed) {
                if (altered) {
                    for(auto d=outputs;d;d>>=8) {
                        const uint8_t mapped[] = {b[0],uint8_t(pmm::first(d)),velocity};
                        scratch.addEvent(mapped,3,event.samplePosition);
                    }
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
        return slot<pmm::Slots?infos[slot]:GroupInfo{};
    }
    void assignGroup(unsigned slot, int ch, const juce::String& name) {
        const std::lock_guard<std::mutex> lock(meta);
        if (slot>=pmm::Slots || ch < -1 || ch>=int(pmm::Channels)) return;
        if (infos[slot].channel != ch) {
            for (unsigned c=0;c<pmm::Channels;++c)
                for (unsigned n=0;n<pmm::Notes;++n)
                    rules.set(c,n,rules.get(c,n) & ~(uint64_t(1) << (8+slot)));
        }
        infos[slot]={name.substring(0,64),ch};
    }
    juce::String remapName(unsigned i) {
        const std::lock_guard<std::mutex> lock(meta);
        return i<pmm::Slots?remapNames[i]:juce::String{};
    }
    void setRemapName(unsigned i,const juce::String& name) {
        const std::lock_guard<std::mutex> lock(meta);
        if(i<pmm::Slots) remapNames[i]=name.substring(0,64);
    }
    // Configuration is not an AU parameter. Notify the host after an edit
    // so it can mark the preset/concert state as changed.
    void configurationEdited() {
        updateHostDisplay(juce::AudioProcessorListener::ChangeDetails{}.withNonParameterStateChanged(true));
    }
    uint64_t restoreRevision() const noexcept {
        return restoredRevision.load(std::memory_order_acquire);
    }
    void getStateInformation(juce::MemoryBlock& block) override {
        const std::lock_guard<std::mutex> lock(meta);
        juce::XmlElement root("PMM");
        root.setAttribute("version",12);
        root.setAttribute("enabled",enabled->get());
        for (unsigned i=0;i<pmm::Slots;++i) {
            auto* g=root.createNewChildElement("G");
            g->setAttribute("id",int(i));
            g->setAttribute("ch",infos[i].channel);
            g->setAttribute("name",infos[i].name);
            g->setAttribute("on",group[i]->get());
            auto* rg=root.createNewChildElement("R");
            rg->setAttribute("id",int(i));
            rg->setAttribute("name",remapNames[i]);
            rg->setAttribute("on",remapGroup[i]->get());
        }
        for (unsigned c=0;c<pmm::Channels;++c)
            for (unsigned n=0;n<pmm::Notes;++n) {
                const auto r=rules.get(c,n);
                const auto mapping=rules.mappings[pmm::index(c,n)].load(std::memory_order_relaxed);
                if (r==pmm::pack(n,false,0) && !mapping) continue;
                auto* x=root.createNewChildElement("N");
                x->setAttribute("ch",int(c)); x->setAttribute("n",int(n));
                x->setAttribute("rule",juce::String::toHexString(juce::int64(r & pmm::BaseMask)));
                x->setAttribute("velocity",int(pmm::velocitySettings(r)));
                if(mapping) {
                    juce::String list;
                    const auto gates=rules.routeGates[pmm::index(c,n)].load(std::memory_order_relaxed);
                    unsigned j=0;
                    for(auto d=mapping;d;d>>=8,++j) {
                        if(list.isNotEmpty()) list+=",";
                        list+=juce::String(pmm::first(d));
                        const auto gate=pmm::routeGate(gates,j);
                        if(gate) list+="@"+juce::String(gate);
                    }
                    x->setAttribute("destinations",list);
                }
            }
        copyXmlToBinary(root,block);
    }
    void setStateInformation(const void* data,int size) override {
        if(data==nullptr || size<=0) return;
        // Parse first. Unsupported or corrupt outer state must not clear the current state.
        const auto* bytes=static_cast<const uint8_t*>(data);
        const bool legacy=size==2 && bytes[0]==1 && bytes[1]<=1;
        std::unique_ptr<juce::XmlElement> root;
        if(!legacy) {
            root=getXmlFromBinary(data,size);
            if(!root || !root->hasTagName("PMM")) return;
            const int version=root->getIntAttribute("version");
            if(version!=4 && version!=10 && version!=11 && version!=12) return;
        }
        std::array<bool,pmm::Slots> groupValues,remapValues;
        groupValues.fill(true); remapValues.fill(true);
        const bool masterValue=legacy ? bytes[1]!=0 : root->getBoolAttribute("enabled",true);
        {
            const std::lock_guard<std::mutex> lock(meta);
            if(legacy) rules.defaults();
            else for(unsigned c=0;c<pmm::Channels;++c)
                for(unsigned n=0;n<pmm::Notes;++n) {
                    rules.set(c,n,pmm::pack(n,false,0));
                    rules.mappings[pmm::index(c,n)].store(0,std::memory_order_relaxed);
                    rules.routeGates[pmm::index(c,n)].store(0,std::memory_order_relaxed);
                }
            for(unsigned i=0;i<pmm::Slots;++i) {
                infos[i]={}; remapNames[i]=juce::String{};
            }
            if(root) {
                for(auto* g:root->getChildIterator()) {
                    const int i=g->getIntAttribute("id",-1);
                    if(i<0 || i>=int(pmm::Slots)) continue;
                    const auto slot=unsigned(i);
                    if(g->hasTagName("R")) {
                        remapNames[slot]=g->getStringAttribute("name").substring(0,64);
                        remapValues[slot]=g->getBoolAttribute("on",true);
                    } else if(g->hasTagName("G")) {
                        const int ch=g->getIntAttribute("ch",-1);
                        if(ch< -1 || ch>=int(pmm::Channels)) continue;
                        infos[slot]={g->getStringAttribute("name").substring(0,64),ch};
                        groupValues[slot]=g->getBoolAttribute("on",true);
                    }
                }
                for(auto* x:root->getChildIterator()) {
                    if(!x->hasTagName("N")) continue;
                    const int c=x->getIntAttribute("ch",-1),n=x->getIntAttribute("n",-1);
                    if(c<0 || c>=int(pmm::Channels) || n<0 || n>=int(pmm::Notes)) continue;
                    const auto r=uint64_t(x->getStringAttribute("rule").getHexValue64());
                    uint32_t mask=pmm::groups(r);
                    for(unsigned i=0;i<pmm::Slots;++i)
                        if(infos[i].channel!=c) mask &= ~(uint32_t(1)<<i);
                    const auto base=pmm::pack(pmm::dest(r),pmm::blocked(r),mask);
                    const auto v=root->getIntAttribute("version")>=10
                        ? pmm::normalizeVelocity(uint32_t(x->getIntAttribute("velocity",0))) : 0u;
                    rules.set(unsigned(c),unsigned(n),pmm::withVelocity(base,v));
                    pmm::Destinations mapping=0;
                    pmm::RouteGates gates=0;
                    if(root->getIntAttribute("version")>=11 &&
                       pmm::parseGatedDestinations(x->getStringAttribute("destinations").toRawUTF8(),mapping,gates)) {
                        const auto i=pmm::index(unsigned(c),unsigned(n));
                        rules.routeGates[i].store(gates,std::memory_order_relaxed);
                        rules.mappings[i].store(mapping,std::memory_order_relaxed);
                    }
                }
            }
        }
        // Never invoke host/parameter listeners while holding the metadata lock.
        // Restore final values only, avoiding intermediate reset notifications.
        for(unsigned i=0;i<pmm::Slots;++i) {
            group[i]->setValueNotifyingHost(groupValues[i]?1.0f:0.0f);
            remapGroup[i]->setValueNotifyingHost(remapValues[i]?1.0f:0.0f);
        }
        enabled->setValueNotifyingHost(masterValue?1.0f:0.0f);
        restoredRevision.fetch_add(1,std::memory_order_release);
        // May be called off the message thread. The broadcaster delivers on the
        // message thread, coalesces pending loads and owns callback lifetime.
        sendChangeMessage();
    }
    pmm::Rules rules;
    juce::AudioParameterBool* enabled=nullptr;
    std::array<juce::AudioParameterBool*,pmm::Slots> group{},remapGroup{};
private:
    void parameterValueChanged(int index,float value) override {
        // Index zero is the master. Group indexes are stable and contiguous.
        if(index<1 || index>int(pmm::Slots*2)) return;
        auto& mask=index<=int(pmm::Slots)?rules.muted:rules.remapMuted;
        const auto bit=uint32_t(1)<<unsigned((index-1)%int(pmm::Slots));
        if(value>=0.5f) mask.fetch_and(~bit,std::memory_order_relaxed);
        else mask.fetch_or(bit,std::memory_order_relaxed);
    }
    void parameterGestureChanged(int,bool) override {}
    pmm::Engine engine;
    juce::MidiBuffer scratch;
    std::mutex meta;
    std::atomic<uint64_t> restoredRevision{0};
    std::array<GroupInfo,pmm::Slots> infos{};
    std::array<juce::String,pmm::Slots> remapNames{};
};

class MatrixEditor final : public juce::AudioProcessorEditor,
                           private juce::ChangeListener
{
public:
    explicit MatrixEditor(PercussionMatrix& owner) : AudioProcessorEditor(owner), p(owner)
    {
        setSize(920,730);
        addAndMakeVisible(title); title.setText("PERCUSSION MIDI MATRIX  /  1.2.1",juce::dontSendNotification);
        title.setFont(juce::Font(juce::FontOptions(20.0f,juce::Font::bold)));
        addAndMakeVisible(channel); channel.setComponentID("midi-channel");
        for (int i=1;i<=16;++i) channel.addItem("Channel "+juce::String(i),i);
        channel.setSelectedId(9);
        channel.onChange=[this]{ refresh(); };
        addAndMakeVisible(master); master.setButtonText("Matrix enabled");
        masterAttach=std::make_unique<juce::ButtonParameterAttachment>(*p.enabled,master,nullptr);
        addAndMakeVisible(mode);
        mode.addItem("Block / allow",1); mode.addItem("Group membership",2); mode.addItem("Remap / velocity",3);
        mode.setSelectedId(1); mode.onChange=[this]{refresh();};
        addAndMakeVisible(slot); slot.setComponentID("mute-group-selector");
        for(int i=1;i<=int(pmm::Slots);++i) slot.addItem("Group "+juce::String(i),i);
        slot.setSelectedId(1); slot.onChange=[this]{refresh();};
        addAndMakeVisible(name); name.setTextToShowWhenEmpty("Group name",juce::Colours::grey);
        addAndMakeVisible(create); create.setButtonText("Assign group");
        create.onClick=[this]{
            if(!currentView()) return;
            const auto g=p.info(gid());
            if (g.channel<0 || g.channel==int(ch())) {
                p.assignGroup(gid(),int(ch()),name.getText().isEmpty() ? "Group "+juce::String(gid()+1) : name.getText());
                edited();
            }
        };
        addAndMakeVisible(remove); remove.setButtonText("Delete group");
        remove.onClick=[this]{if(!currentView()) return; p.assignGroup(gid(),-1,{});edited();};
        addAndMakeVisible(groupOn); groupOn.setButtonText("Group enabled");
        addAndMakeVisible(remapSlot); remapSlot.setComponentID("remap-group-selector");
        for(int i=1;i<=int(pmm::Slots);++i) remapSlot.addItem("Remap Group "+juce::String(i),i);
        remapSlot.setSelectedId(1,juce::dontSendNotification);
        remapSlot.onChange=[this]{refreshRemapGroup();};
        addAndMakeVisible(remapNameField);
        remapNameField.setTextToShowWhenEmpty("Optional remap group name",juce::Colours::grey);
        addAndMakeVisible(renameRemap); renameRemap.setButtonText("Save name");
        renameRemap.onClick=[this]{if(!currentView()) return; p.setRemapName(rgid(),remapNameField.getText());edited();};
        addAndMakeVisible(remapOn); remapOn.setButtonText("Remap enabled");
        addAndMakeVisible(remapHint);
        remapHint.setText("Use note@group, e.g. 110,98@1",juce::dontSendNotification);
        addAndMakeVisible(all); all.setButtonText("Allow all");
        all.onClick=[this]{ if(!currentView()) return; for(unsigned n=0;n<128;++n) p.rules.set(ch(),n,p.rules.get(ch(),n)&~uint64_t(pmm::Block)); edited(); };
        addAndMakeVisible(none); none.setButtonText("Block all");
        none.onClick=[this]{ if(!currentView()) return; for(unsigned n=0;n<128;++n) p.rules.set(ch(),n,p.rules.get(ch(),n)|pmm::Block); edited(); };
        addAndMakeVisible(target); target.setComponentID("remap-target");
        target.setTextToShowWhenEmpty("Destinations: 110,98@1,76@2",juce::Colours::grey);
        addAndMakeVisible(remapStatus);
        addAndMakeVisible(apply); apply.setButtonText("Apply remap");
        apply.onClick=[this]{
            if(!currentView()) return;
            pmm::Destinations d=0; pmm::RouteGates gates=0;
            if(!pmm::parseGatedDestinations(target.getText().toRawUTF8(),d,gates)) {
                remapStatus.setText("1-8 notes; optional @1-32",juce::dontSendNotification);
                return;
            }
            const auto i=pmm::index(ch(),selected);
            p.rules.routeGates[i].store(gates,std::memory_order_relaxed);
            p.rules.mappings[i].store(d,std::memory_order_relaxed);
            edited();
        };
        addAndMakeVisible(clear); clear.setButtonText("Remove remap");
        clear.onClick=[this]{
            if(!currentView()) return;
            // Publish identity first, then make the legacy fallback identity too.
            auto& mapping=p.rules.mappings[pmm::index(ch(),selected)];
            p.rules.routeGates[pmm::index(ch(),selected)].store(0,std::memory_order_relaxed);
            mapping.store(pmm::single(selected),std::memory_order_relaxed);
            const auto r=p.rules.get(ch(),selected);
            p.rules.set(ch(),selected,pmm::withVelocity(pmm::pack(selected,pmm::blocked(r),pmm::groups(r)),pmm::velocitySettings(r)));
            // Keep the authoritative identity mapping to avoid a two-word race.
            edited();
        };
        addAndMakeVisible(detail);
        addAndMakeVisible(reloadView); reloadView.setButtonText("Refresh view");
        reloadView.onClick=[this]{refresh();};
        addAndMakeVisible(velocityTitle);
        velocityTitle.setText("VELOCITY  /  selected input note  /  Apply to save",juce::dontSendNotification);
        velocityTitle.setFont(juce::Font(juce::FontOptions(14.0f,juce::Font::bold)));
        addAndMakeVisible(offsetOn); offsetOn.setButtonText("Offset");
        addAndMakeVisible(limitOn); limitOn.setButtonText("Min / max");
        configureSlider(offset,-126,126); configureSlider(minimum,1,127); configureSlider(maximum,1,127);
        offset.setTooltip("Signed velocity adjustment, before limiting");
        minimum.setTooltip("Minimum attack velocity"); maximum.setTooltip("Maximum attack velocity");
        addAndMakeVisible(offsetLabel); offsetLabel.setText("Offset",juce::dontSendNotification);
        addAndMakeVisible(minLabel); minLabel.setText("Min",juce::dontSendNotification);
        addAndMakeVisible(maxLabel); maxLabel.setText("Max",juce::dontSendNotification);
        addAndMakeVisible(applyVelocity); applyVelocity.setButtonText("Apply velocity");
        applyVelocity.onClick=[this]{
            if(!currentView()) return;
            const auto r=p.rules.get(ch(),selected);
            const auto v=pmm::packVelocity(int(offset.getValue()),int(minimum.getValue()),int(maximum.getValue()),
                                           offsetOn.getToggleState(),limitOn.getToggleState());
            p.rules.set(ch(),selected,pmm::withVelocity(r,v)); edited();
        };
        addAndMakeVisible(clearVelocity); clearVelocity.setButtonText("Reset velocity");
        clearVelocity.onClick=[this]{
            if(!currentView()) return;
            p.rules.set(ch(),selected,pmm::withVelocity(p.rules.get(ch(),selected),0)); edited();
        };
        minimum.onValueChange=[this]{
            if(minimum.getValue()>maximum.getValue()) maximum.setValue(minimum.getValue(),juce::dontSendNotification);
        };
        maximum.onValueChange=[this]{
            if(maximum.getValue()<minimum.getValue()) minimum.setValue(maximum.getValue(),juce::dontSendNotification);
        };
        offsetOn.onClick=[this]{updateVelocityControls();};
        limitOn.onClick=[this]{updateVelocityControls();};
        for(unsigned n=0;n<128;++n) {
            addAndMakeVisible(notes[n]); notes[n].setComponentID("note-"+juce::String(n));
            notes[n].setLookAndFeel(&noteLook);
            notes[n].onClick=[this,n]{
                if(!currentView()) return;
                auto r=p.rules.get(ch(),n);
                bool changed=false;
                if(mode.getSelectedId()==1) {p.rules.set(ch(),n,r^pmm::Block);changed=true;}
                if(mode.getSelectedId()==2 && p.info(gid()).channel==int(ch())) {
                    p.rules.set(ch(),n,r^(uint64_t(1)<<(8+gid())));changed=true;
                }
                selected=n;
                if(changed) edited(); else refresh();
            };
        }
        p.addChangeListener(this);
        refresh();
    }
    ~MatrixEditor() override {
        p.removeChangeListener(this);
        for(auto& b:notes) b.setLookAndFeel(nullptr);
    }
    void paint(juce::Graphics& g) override { g.fillAll(juce::Colour(0xff20262c)); }
    void resized() override {
        auto a=getLocalBounds().reduced(14);
        title.setBounds(a.removeFromTop(32));
        auto row=a.removeFromTop(34); channel.setBounds(row.removeFromLeft(125).reduced(2));
        master.setBounds(row.removeFromLeft(160).reduced(2)); mode.setBounds(row.removeFromLeft(180).reduced(2));
        row=a.removeFromTop(34); slot.setBounds(row.removeFromLeft(175).reduced(2));
        name.setBounds(row.removeFromLeft(140).reduced(2)); create.setBounds(row.removeFromLeft(105).reduced(2));
        remove.setBounds(row.removeFromLeft(100).reduced(2)); groupOn.setBounds(row.reduced(2));
        row=a.removeFromTop(36); remapSlot.setBounds(row.removeFromLeft(205).reduced(2));
        remapNameField.setBounds(row.removeFromLeft(180).reduced(2));
        renameRemap.setBounds(row.removeFromLeft(90).reduced(2));
        remapOn.setBounds(row.removeFromLeft(140).reduced(2));
        remapHint.setBounds(row.reduced(2));
        row=a.removeFromTop(30); all.setBounds(row.removeFromLeft(100).reduced(2));
        none.setBounds(row.removeFromLeft(100).reduced(2)); reloadView.setBounds(row.removeFromRight(110).reduced(2)); detail.setBounds(row.reduced(2));
        const int w=a.getWidth()/16, h=42;
        for(unsigned n=0;n<128;++n)
            notes[n].setBounds(a.getX()+int(n%16)*w,a.getY()+int(n/16)*h,w,h);
        a.removeFromTop(h*8+8);
        row=a.removeFromTop(36); target.setBounds(row.removeFromLeft(365).reduced(2));
        apply.setBounds(row.removeFromLeft(135).reduced(2)); clear.setBounds(row.removeFromLeft(135).reduced(2));
        remapStatus.setBounds(row.reduced(2));
        velocityTitle.setBounds(a.removeFromTop(25));
        row=a.removeFromTop(34);
        offsetOn.setBounds(row.removeFromLeft(78).reduced(2)); offsetLabel.setBounds(row.removeFromLeft(43));
        offset.setBounds(row.removeFromLeft(135).reduced(2));
        limitOn.setBounds(row.removeFromLeft(95).reduced(2)); minLabel.setBounds(row.removeFromLeft(30));
        minimum.setBounds(row.removeFromLeft(120).reduced(2)); maxLabel.setBounds(row.removeFromLeft(32));
        maximum.setBounds(row.reduced(2));
        row=a.removeFromTop(34); applyVelocity.setBounds(row.removeFromLeft(150).reduced(2));
        clearVelocity.setBounds(row.removeFromLeft(150).reduced(2));
    }
private:
    void changeListenerCallback(juce::ChangeBroadcaster* source) override {
        if(source==&p && displayedRevision!=p.restoreRevision()) refresh();
    }
    bool currentView() {
        if(displayedRevision==p.restoreRevision()) return true;
        refresh();
        return false; // Do not apply a click based on stale controls.
    }
    void edited() {
        refresh();
        p.configurationEdited();
    }
    pmm::Destinations destinations(unsigned n,uint64_t rule) const {
        const auto d=p.rules.mappings[pmm::index(ch(),n)].load(std::memory_order_relaxed);
        return d?d:pmm::single(pmm::dest(rule));
    }
    static juce::String destinationText(pmm::Destinations d,pmm::RouteGates gates=0) {
        juce::String result;
        unsigned j=0;
        for(;d;d>>=8,++j) {
            if(result.isNotEmpty()) result+=", ";
            result+=juce::String(pmm::first(d));
            const auto gate=pmm::routeGate(gates,j);
            if(gate) result+="@"+juce::String(gate);
        }
        return result;
    }
    void configureSlider(juce::Slider& s,int lo,int hi) {
        addAndMakeVisible(s); s.setRange(lo,hi,1);
        s.setSliderStyle(juce::Slider::LinearHorizontal);
        s.setTextBoxStyle(juce::Slider::TextBoxRight,false,48,22);
    }
    void updateVelocityControls() {
        offset.setEnabled(offsetOn.getToggleState());
        minimum.setEnabled(limitOn.getToggleState());
        maximum.setEnabled(limitOn.getToggleState());
    }
    unsigned ch() const { return pmm::selectionIndex(channel.getSelectedId(),pmm::Channels); }
    unsigned gid() const { return pmm::selectionIndex(slot.getSelectedId(),pmm::Slots); }
    unsigned rgid() const {return pmm::selectionIndex(remapSlot.getSelectedId(),pmm::Slots);}
    void refreshRemapGroup() {
        const auto selected=rgid();
        std::array<juce::String,pmm::Slots> labels;
        for(unsigned i=0;i<pmm::Slots;++i) {
            const auto n=p.remapName(i);
            labels[i]="Remap Group "+juce::String(i+1)+(n.isNotEmpty()?" - "+n:juce::String{});
        }
        pmm::refreshGroupLabels(remapSlot,selected,labels,juce::dontSendNotification);
        remapNameField.setText(p.remapName(selected),false);
        if(remapAttached!=int(selected)) {
            remapAttach.reset();
            remapAttach=std::make_unique<juce::ButtonParameterAttachment>(*p.remapGroup[selected],remapOn,nullptr);
            remapAttached=int(selected);
        }
    }
    void refresh() {
        displayedRevision=p.restoreRevision();
        refreshRemapGroup();
        const auto selectedGroup=gid();
        const auto g=p.info(selectedGroup);
        std::array<juce::String,pmm::Slots> labels;
        for(unsigned i=0;i<pmm::Slots;++i) {
            const auto info=p.info(i);
            labels[i]="Group "+juce::String(i+1)+(info.name.isNotEmpty()?" - "+info.name:juce::String{});
        }
        pmm::refreshGroupLabels(slot,selectedGroup,labels,juce::dontSendNotification);
        name.setText(g.name,false);
        create.setEnabled(g.channel<0 || g.channel==int(ch()));
        remove.setEnabled(g.channel>=0);
        if (attached!=int(selectedGroup)) {
            groupAttach.reset();
            groupAttach=std::make_unique<juce::ButtonParameterAttachment>(*p.group[selectedGroup],groupOn,nullptr);
            attached=int(selectedGroup);
        }
        groupOn.setEnabled(g.channel>=0);
        for(unsigned n=0;n<128;++n) {
            const auto r=p.rules.get(ch(),n);
            const bool member=(pmm::groups(r)&(uint32_t(1)<<selectedGroup))!=0;
            const auto d=destinations(n,r);
            const auto gates=p.rules.routeGates[pmm::index(ch(),n)].load(std::memory_order_relaxed);
            auto label=juce::String(n);
            if(pmm::destinationCount(d)>1) label+=" +"+juce::String(pmm::destinationCount(d));
            else if(pmm::first(d)!=n) label+=">"+juce::String(pmm::first(d));
            if(pmm::first(d)==n && pmm::destinationCount(d)==1 && (pmm::velocitySettings(r)&(pmm::OffsetEnabled|pmm::LimitEnabled))) label+="*";
            notes[n].setButtonText(label);
            const auto colour=mode.getSelectedId()==2
                ? (member?juce::Colour(0xff327cad):juce::Colour(0xff394149))
                : (pmm::blocked(r)?juce::Colour(0xff923d3d):juce::Colour(0xff28674d));
            notes[n].setColour(juce::TextButton::buttonColourId,colour);
            notes[n].setColour(juce::TextButton::textColourOffId,n==selected?juce::Colour(0xffffdc88):juce::Colours::white);
            const auto v=pmm::velocitySettings(r);
            notes[n].setTooltip("Note "+juce::String(n)+" -> "+destinationText(d,gates)
                + " | Offset "+juce::String(pmm::offsetOf(v)) + " | Limits "
                + juce::String(pmm::minOf(v))+"-"+juce::String(pmm::maxOf(v)));
        }
        const auto r=p.rules.get(ch(),selected);
        const auto d=destinations(selected,r);
        const auto gates=p.rules.routeGates[pmm::index(ch(),selected)].load(std::memory_order_relaxed);
        detail.setText("Note "+juce::String(selected)+"  ->  "+destinationText(d,gates)
                       +(g.channel>=0?"   | Group CH "+juce::String(g.channel+1):"   | Empty group"),
                       juce::dontSendNotification);
        target.setText(destinationText(d,gates),false);
        remapStatus.setText("",juce::dontSendNotification);
        const auto v=pmm::velocitySettings(r);
        offset.setValue(pmm::offsetOf(v),juce::dontSendNotification);
        minimum.setValue(pmm::minOf(v),juce::dontSendNotification);
        maximum.setValue(pmm::maxOf(v),juce::dontSendNotification);
        offsetOn.setToggleState((v&pmm::OffsetEnabled)!=0,juce::dontSendNotification);
        limitOn.setToggleState((v&pmm::LimitEnabled)!=0,juce::dontSendNotification);
        updateVelocityControls();
        velocityTitle.setText("VELOCITY / saved rule: 40 -> "+juce::String(int(pmm::transformVelocity(40,v)))+
            "   80 -> "+juce::String(int(pmm::transformVelocity(80,v)))+
            "   120 -> "+juce::String(int(pmm::transformVelocity(120,v)))+
            "  / Apply velocity to save",juce::dontSendNotification);
    }
    struct NoteLook final : juce::LookAndFeel_V4 {
        juce::Font getTextButtonFont(juce::TextButton&,int) override {
            return juce::Font(juce::FontOptions(11.0f));
        }
    } noteLook;
    PercussionMatrix& p;
    juce::Label title,detail,velocityTitle,offsetLabel,minLabel,maxLabel,remapStatus;
    juce::ComboBox channel,mode,slot,remapSlot;
    juce::TextEditor remapNameField;
    juce::TextButton renameRemap;
    juce::ToggleButton remapOn;
    juce::Label remapHint;
    juce::TextEditor name;
    juce::ToggleButton master,groupOn,offsetOn,limitOn;
    juce::TextButton create,remove,all,none,apply,clear,applyVelocity,clearVelocity,reloadView;
    juce::TextEditor target;
    juce::Slider offset,minimum,maximum;
    std::array<juce::TextButton,128> notes;
    std::unique_ptr<juce::ButtonParameterAttachment> masterAttach,groupAttach,remapAttach;
    unsigned selected=36;
    uint64_t displayedRevision=0;
    int attached=-1,remapAttached=-1;
};
juce::AudioProcessorEditor* PercussionMatrix::createEditor() { return new MatrixEditor(*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new PercussionMatrix(); }
