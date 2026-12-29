#include <JuceHeader.h>
#include <array>
using namespace juce;

static const char* ids[] = {"reverb","delay","chorus","eq","attack","release","tone","output"};
static const char* cats[] = {"REQUINTO LEAD","SEGUNDA GUITARRA","RITMOS","MAMBOS","ARPEGIOS","RASGUEOS",
  "BACHATA ROMÁNTICA","BACHATA MODERNA","BACHATA URBANA","MELODÍAS","AMBIENTALES"};
static const char* names[] = {"Clásico","Dulce","Brillante","Tradicional","Clean","Cibaeño","Suave","Caliente","Cristal","Nocturno"};
constexpr int perCat = 30, numCats = 11;
static String u8(const char* s) { return String::fromUTF8(s); }
static String presetName(int i) {
    return u8(names[(i % perCat) % 10]) + " " + String((i % perCat) / 10 + 1) + " - " + u8(cats[i / perCat]).toLowerCase();
}

struct Sample { AudioBuffer<float> data; double rate = 44100; int root = 60; bool mute = false; };

struct Voice {
    std::array<float, 8192> line {};
    int write = 0, note = -1, wait = 0, age = 0, trem = 0;
    float freq = 110, target = 110, glide = 1, last = 0, env = 0, vel = 0;
    double pos = 0; const Sample* smp = nullptr;
    bool active = false, held = false;
};

class Processor : public AudioProcessor {
public:
    AudioProcessorValueTreeState state { *this, nullptr, "BGP", layout() };
    MidiKeyboardState keys;
    std::atomic<float> level { 0 };
    int preset = 0;

    static AudioProcessorValueTreeState::ParameterLayout layout() {
        AudioProcessorValueTreeState::ParameterLayout l;
        const float def[] = {.25f,.15f,.15f,.5f,.02f,.35f,.65f,.75f};
        for (int i = 0; i < 8; ++i)
            l.add(std::make_unique<AudioParameterFloat>(ParameterID{ids[i],1}, String(ids[i]).toUpperCase(), 0.f, 1.f, def[i]));
        l.add(std::make_unique<AudioParameterChoice>(ParameterID{"art",1}, "Articulation", StringArray{"Legato","Mute","Slide","Tremolo"}, 0));
        l.add(std::make_unique<AudioParameterChoice>(ParameterID{"pattern",1}, "Pattern", StringArray{"Off","Arpegio","Rasgueo","Mambo","Segunda"}, 0));
        l.add(std::make_unique<AudioParameterFloat>(ParameterID{"dyn",1}, "Velocity Dynamics", 0.f, 1.f, .8f));
        return l;
    }

    Processor() : AudioProcessor(BusesProperties().withOutput("Output", AudioChannelSet::stereo(), true)) { loadSamples(); }

    // Muestras reales: Documentos/BachataGuitarPro/Samples/60.wav, mute_60.wav
    void loadSamples() {
        auto dir = File::getSpecialLocation(File::userDocumentsDirectory).getChildFile("BachataGuitarPro/Samples");
        dir.createDirectory();
        AudioFormatManager fm; fm.registerBasicFormats();
        for (auto& f : dir.findChildFiles(File::findFiles, false, "*.wav")) {
            auto n = f.getFileNameWithoutExtension();
            bool mute = n.startsWithIgnoreCase("mute_");
            if (mute) n = n.substring(5);
            if (! n.containsOnly("0123456789")) continue;
            std::unique_ptr<AudioFormatReader> r(fm.createReaderFor(f));
            if (! r || r->lengthInSamples < 2) continue;
            auto* s = samples.add(new Sample());
            const int len = (int) jmin<int64>(r->lengthInSamples, (int64) (r->sampleRate * 12));
            s->data.setSize(1, len); r->read(&s->data, 0, len, 0, true, false);
            s->rate = r->sampleRate; s->root = n.getIntValue(); s->mute = mute;
        }
    }

    void applyPreset(int i) {
        preset = i; const int c = i / perCat, v = i % perCat;
        Random r(1000 + i);
        const float rev[] = {.22f,.15f,.12f,.2f,.3f,.18f,.4f,.25f,.2f,.3f,.7f};
        const int pat[] = {0,4,4,3,1,2,0,0,0,0,0};
        auto set = [this](const char* id, float x) { auto* p = state.getParameter(id); p->setValueNotifyingHost(p->convertTo0to1(x)); };
        auto j = [&r](float x) { return jlimit(0.f, 1.f, x + r.nextFloat() * .2f - .1f); };
        set("reverb", j(rev[c])); set("delay", j(c == 10 ? .45f : .15f)); set("chorus", j(c == 7 || c == 8 ? .4f : .12f));
        set("eq", j(.55f)); set("attack", r.nextFloat() * .05f); set("release", j(c == 10 ? .8f : .35f));
        set("tone", jlimit(0.f, 1.f, .45f + .05f * (float) (v % 10))); set("output", .75f);
        set("pattern", (float) pat[c]); set("art", 0.f);
    }

    void prepareToPlay(double sr, int block) override {
        rate = sr;
        chorus.prepare({ sr, (uint32) block, 2 }); chorus.setRate(.8f); chorus.setDepth(.25f); chorus.setCentreDelay(8.f);
        reverb.setSampleRate(sr);
        echo.setSize(2, (int) (sr * 3)); echo.clear(); echoPos = 0;
        for (auto& f : eqF) f.reset();
        for (auto& f : toneF) f.reset();
        for (auto& v : voices) v.active = false;
        held.clear(); beat = 0; lastStep = -1;
    }
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& l) const override { return l.getMainOutputChannelSet() == AudioChannelSet::stereo(); }

    void processBlock(AudioBuffer<float>& buf, MidiBuffer& midi) override {
        ScopedNoDenormals nd; buf.clear();
        const int n = buf.getNumSamples();
        keys.processNextMidiBuffer(midi, 0, n, true);
        double bpm = 130;
        if (auto* ph = getPlayHead())
            if (auto p = ph->getPosition()) {
                if (auto b = p->getBpm()) bpm = *b;
                if (p->getIsPlaying()) if (auto q = p->getPpqPosition()) beat = *q;
            }
        auto it = midi.begin();
        auto* l = buf.getWritePointer(0);
        for (int i = 0; i < n; ++i) {
            while (it != midi.end() && (*it).samplePosition <= i) { handle((*it).getMessage()); ++it; }
            const int pattern = (int) par("pattern");
            if (pattern > 0 && ! held.isEmpty()) {
                const double div = pattern == 3 ? 4.0 : 2.0;
                const int64 step = (int64) std::floor(beat * div);
                if (step != lastStep) { lastStep = step; playStep(pattern, (int) (((step % 8) + 8) % 8)); }
            }
            beat += bpm / (60.0 * rate);
            float out = 0;
            for (auto& v : voices) if (v.active) out += render(v, (int) (rate * 60.0 / bpm / 8.0));
            l[i] = out * .5f;
        }
        buf.copyFrom(1, 0, buf, 0, 0, n);
        effects(buf, bpm);
        level = buf.getMagnitude(0, n);
    }

    AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const String getName() const override { return "BACHATA GUITAR PRO"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 4; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const String getProgramName(int) override { return {}; }
    void changeProgramName(int, const String&) override {}
    void getStateInformation(MemoryBlock& d) override {
        auto t = state.copyState(); t.setProperty("preset", preset, nullptr);
        if (auto x = t.createXml()) copyXmlToBinary(*x, d);
    }
    void setStateInformation(const void* d, int size) override {
        if (auto x = getXmlFromBinary(d, size)) {
            auto t = ValueTree::fromXml(*x);
            if (t.isValid()) { preset = jlimit(0, numCats * perCat - 1, (int) t.getProperty("preset", 0)); state.replaceState(t); }
        }
    }

private:
    std::array<Voice, 16> voices;
    OwnedArray<Sample> samples;
    SortedSet<int> held;
    dsp::Chorus<float> chorus; Reverb reverb; AudioBuffer<float> echo;
    IIRFilter eqF[2], toneF[2];
    Random rnd;
    double rate = 44100, beat = 0; int64 lastStep = -1; int echoPos = 0, counter = 0; float heldVel = .8f;

    float par(const char* id) const { return state.getRawParameterValue(id)->load(); }

    void handle(const MidiMessage& m) {
        if (m.isAllNotesOff() || m.isAllSoundOff()) { held.clear(); for (auto& v : voices) v.held = false; return; }
        if (! m.isNoteOnOrOff()) return;
        const int note = m.getNoteNumber(), art = (int) par("art");
        const bool patterned = par("pattern") > .5f;
        if (note >= 24 && note <= 27) { // keyswitches
            if (m.isNoteOn()) state.getParameter("art")->setValueNotifyingHost((float) (note - 24) / 3.f);
            return;
        }
        if (note < 28 || note > 100) return;
        if (m.isNoteOn()) {
            if (held.isEmpty()) lastStep = -1;
            held.add(note); heldVel = m.getFloatVelocity();
            if (patterned) return;
            if (art == 0 || art == 2) // hammer-on / pull-off / slide
                for (auto& v : voices)
                    if (v.active && v.held && std::abs(v.note - note) <= (art == 0 ? 5 : 12)) { retune(v, note, art); return; }
            pluck(note, heldVel, 0);
        } else {
            held.removeValue(note);
            if (patterned) { if (held.isEmpty()) for (auto& v : voices) v.held = false; return; }
            for (auto& v : voices)
                if (v.held && v.note == note) {
                    if (art == 0 && held.size() == 1 && std::abs(held[0] - note) <= 5) retune(v, held[0], art);
                    else v.held = false;
                }
        }
    }

    void retune(Voice& v, int note, int art) {
        v.note = note; v.target = (float) MidiMessage::getMidiNoteInHertz(note);
        v.glide = 1.f - std::exp(-1.f / (float) (rate * (art == 2 ? .08 : .006)));
    }

    void pluck(int note, float velocity, int wait) {
        Voice* v = &voices[0];
        for (auto& x : voices) { if (! x.active) { v = &x; break; } if (x.age < v->age) v = &x; }
        const float dyn = par("dyn");
        v->note = note; v->freq = v->target = (float) MidiMessage::getMidiNoteInHertz(note);
        v->vel = 1.f - dyn + dyn * velocity; v->wait = wait; v->age = ++counter;
        v->env = 0; v->last = 0; v->pos = 0; v->trem = 0; v->write = 0; v->active = v->held = true;
        v->smp = nullptr; int best = 1000; const bool mute = (int) par("art") == 1;
        for (auto* s : samples) {
            const int d = std::abs(s->root - note) + (s->mute == mute ? 0 : 500);
            if (d < best) { best = d; v->smp = s; }
        }
        excite(*v);
    }

    // Cuerda modelada (Karplus-Strong): suena cuando no hay muestras
    void excite(Voice& v) {
        const int len = jlimit(2, 8000, (int) (rate / v.freq));
        const int pick = jmax(1, len / 7);
        v.line.fill(0.f);
        float prev = 0; const float bright = .35f + .6f * par("tone") * v.vel;
        std::array<float, 8192> noise;
        for (int i = 0; i < len; ++i) { prev += bright * (rnd.nextFloat() * 2 - 1 - prev); noise[(size_t) i] = prev; }
        for (int i = 0; i < len; ++i) v.line[(size_t) i] = noise[(size_t) i] - noise[(size_t) ((i + pick) % len)];
        v.write = len;
    }

    float render(Voice& v, int tremLen) {
        if (v.wait > 0) { --v.wait; return 0; }
        const int art = (int) par("art");
        v.freq += v.glide * (v.target - v.freq);
        if (art == 3 && v.held && ++v.trem >= tremLen) { v.trem = 0; v.pos = 0; excite(v); }
        float s = 0;
        if (v.smp != nullptr) {
            const int i = (int) v.pos, len = v.smp->data.getNumSamples();
            if (i >= len - 1) { if (art != 3 || ! v.held) v.active = false; }
            else {
                auto* d = v.smp->data.getReadPointer(0);
                s = d[i] + (float) (v.pos - i) * (d[i + 1] - d[i]);
                v.pos += v.freq / MidiMessage::getMidiNoteInHertz(v.smp->root) * v.smp->rate / rate;
            }
        } else {
            float read = (float) v.write - (float) rate / v.freq + .3f;
            while (read < 0) read += 8192.f;
            const int i = (int) read; const float f = read - (float) i;
            const float x = v.line[(size_t) (i & 8191)] * (1 - f) + v.line[(size_t) ((i + 1) & 8191)] * f;
            const float t60 = art == 1 ? .18f : (v.held ? 4.f : 1.5f);
            s = .6f * x + .4f * v.last; v.last = x;
            v.line[(size_t) v.write] = s * std::pow(.001f, 1.f / (v.freq * t60));
            v.write = (v.write + 1) & 8191;
        }
        const float a = .001f + par("attack") * .5f, r = .03f + par("release") * 2.5f;
        if (v.held) v.env = jmin(1.f, v.env + 1.f / (float) (a * rate));
        else { v.env *= std::exp(-6.9f / (float) (r * rate)); if (v.env < .0005f) v.active = false; }
        return s * v.env * v.vel;
    }

    void playStep(int pattern, int step) {
        const int size = held.size();
        if (pattern == 2) { // rasgueo: abajo / arriba
            for (int i = 0; i < size; ++i)
                pluck(held[step % 2 ? size - 1 - i : i], heldVel * (step % 4 == 3 ? 1.f : .75f), (int) (i * rate * .012));
            return;
        }
        const int arp[] = {0,1,2,3,2,1,2,3}, mambo[] = {0,2,1,2,3,2,1,2}, segunda[] = {0,2,1,2,0,2,3,3};
        const int idx = (pattern == 1 ? arp : pattern == 3 ? mambo : segunda)[step];
        const int note = held[idx % size] + (idx >= size ? 12 : 0);
        for (auto& v : voices) if (v.note == note) v.held = false;
        pluck(note, heldVel * (step % 4 == 0 ? 1.f : .8f), 0);
    }

    void effects(AudioBuffer<float>& b, double bpm) {
        const int n = b.getNumSamples();
        const auto eq = IIRCoefficients::makePeakFilter(rate, 2500, .7, Decibels::decibelsToGain((par("eq") - .5f) * 24.f));
        const auto tone = IIRCoefficients::makeLowPass(rate, 1500.0 + par("tone") * jmin(14000.0, rate * .4));
        for (int c = 0; c < 2; ++c) {
            eqF[c].setCoefficients(eq); toneF[c].setCoefficients(tone);
            eqF[c].processSamples(b.getWritePointer(c), n); toneF[c].processSamples(b.getWritePointer(c), n);
        }
        chorus.setMix(par("chorus") * .6f);
        dsp::AudioBlock<float> block(b); dsp::ProcessContextReplacing<float> ctx(block); chorus.process(ctx);
        const int size = echo.getNumSamples();
        const int time = jlimit(1, size - 1, (int) (rate * 60.0 / jmax(20.0, bpm) * .75));
        const float mix = par("delay") * .6f;
        for (int i = 0; i < n; ++i) {
            for (int c = 0; c < 2; ++c) {
                const float d = echo.getSample(c, (echoPos - time + size) % size), in = b.getSample(c, i);
                echo.setSample(c, echoPos, in + d * .38f); b.setSample(c, i, in + d * mix);
            }
            echoPos = (echoPos + 1) % size;
        }
        Reverb::Parameters p; p.roomSize = .72f; p.damping = .45f; p.wetLevel = par("reverb") * .4f; p.dryLevel = .7f;
        reverb.setParameters(p);
        reverb.processStereo(b.getWritePointer(0), b.getWritePointer(1), n);
        b.applyGain(par("output") * 1.4f);
    }
};

const Colour gold(0xffffc81e), dark(0xff111111);

struct Look : LookAndFeel_V4 {
    Look() {
        setColour(TextButton::buttonColourId, Colour(0xff222222));
        setColour(TextButton::buttonOnColourId, gold);
        setColour(TextButton::textColourOnId, Colours::black);
        setColour(TextEditor::backgroundColourId, dark);
        setColour(ListBox::backgroundColourId, dark);
    }
    void drawRotarySlider(Graphics& g, int x, int y, int w, int h, float pos, float a0, float a1, Slider&) override {
        auto c = Rectangle<int>(x, y, w, h).toFloat().getCentre();
        const float r = (float) w * .5f - 3, a = a0 + pos * (a1 - a0);
        g.setColour(Colour(0xff252422)); g.fillEllipse(c.x - r - 3, c.y - r - 3, 2 * r + 6, 2 * r + 6);
        Path arc; arc.addCentredArc(c.x, c.y, r - 2, r - 2, 0, a0, a, true);
        g.setColour(gold); g.strokePath(arc, PathStrokeType(5));
        g.setGradientFill(ColourGradient(Colour(0xff555555), c.x, c.y - r, Colours::black, c.x, c.y + r, false));
        g.fillEllipse(c.x - r + 9, c.y - r + 9, 2 * r - 18, 2 * r - 18);
        g.setColour(Colours::white);
        g.drawLine(Line<float>(c.getPointOnCircumference(8, a), c.getPointOnCircumference(r - 12, a)), 4);
    }
};

struct List : ListBoxModel {
    StringArray items; int selected = 0; std::function<void(int)> click;
    int getNumRows() override { return items.size(); }
    void paintListBoxItem(int i, Graphics& g, int w, int h, bool) override {
        if (i == selected) g.fillAll(gold);
        g.setColour(i == selected ? Colours::black : Colours::white); g.setFont(FontOptions(22.f, Font::bold));
        g.drawText(items[i], 16, 0, w - 20, h, Justification::centredLeft);
    }
    void listBoxItemClicked(int i, const MouseEvent&) override { if (click) click(i); }
};

// Lienzo del tamaño exacto de la imagen (1536 x 1024)
struct Canvas : Component, Timer {
    Processor& p; Look look;
    Image bg = ImageCache::getFromMemory(BinaryData::ui_png, BinaryData::ui_pngSize);
    Slider knobs[8], dyn; OwnedArray<AudioProcessorValueTreeState::SliderAttachment> att;
    std::unique_ptr<AudioProcessorValueTreeState::SliderAttachment> dynAtt;
    std::unique_ptr<AudioProcessorValueTreeState::ComboBoxAttachment> patAtt;
    TextButton arts[4], tabs[4]; ComboBox pattern; Label info;
    TextEditor search; List catModel, preModel; ListBox catBox, preBox;
    MidiKeyboardComponent keyboard { p.keys, MidiKeyboardComponent::horizontalKeyboard };
    Array<int> shown; float meter = 0;

    Canvas(Processor& pr) : p(pr) {
        setLookAndFeel(&look);
        const int kx[] = {473,613,754,890,1025,1162,1302,1439};
        for (int i = 0; i < 8; ++i) {
            auto& k = knobs[i]; addAndMakeVisible(k);
            k.setSliderStyle(Slider::RotaryHorizontalVerticalDrag); k.setTextBoxStyle(Slider::NoTextBox, false, 0, 0);
            k.setBounds(kx[i] - 49, 665, 98, 98);
            att.add(new AudioProcessorValueTreeState::SliderAttachment(p.state, ids[i], k));
        }
        const char* an[] = {"LEGATO","MUTE","SLIDE","TREMOLO"};
        const int ax[] = {30,134,228,319}, aw[] = {89,78,77,97};
        for (int i = 0; i < 4; ++i) {
            addAndMakeVisible(arts[i]); arts[i].setButtonText(an[i]); arts[i].setBounds(ax[i], 853, aw[i], 52);
            arts[i].onClick = [this, i] { p.state.getParameter("art")->setValueNotifyingHost((float) i / 3.f); };
        }
        const int tx[] = {125,388,672,972}, tw[] = {250,268,270,285};
        for (int i = 0; i < 4; ++i) {
            addAndMakeVisible(tabs[i]); tabs[i].setBounds(tx[i], 99, tw[i], 46);
            tabs[i].setColour(TextButton::buttonColourId, Colours::transparentBlack);
            tabs[i].onClick = [this, i] { showTab(i); };
        }
        addChildComponent(info); info.setBounds(420, 170, 1090, 250); info.setFont(FontOptions(28.f));
        info.setColour(Label::backgroundColourId, dark.withAlpha(.93f)); info.setJustificationType(Justification::centred);
        addChildComponent(pattern); pattern.addItemList({"Off","Arpegio","Rasgueo","Mambo","Segunda"}, 1);
        pattern.setBounds(815, 360, 300, 45);
        patAtt = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(p.state, "pattern", pattern);
        addChildComponent(dyn); dyn.setBounds(665, 360, 600, 45);
        dynAtt = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(p.state, "dyn", dyn);

        addAndMakeVisible(search); search.setBounds(19, 170, 361, 50); search.setFont(FontOptions(24.f));
        search.setTextToShowWhenEmpty("Search Preset...", Colours::grey); search.onTextChange = [this] { filter(); };
        for (auto* c : cats) catModel.items.add(u8(c));
        catModel.selected = p.preset / perCat;
        catModel.click = [this](int i) { catModel.selected = i; search.clear(); filter(); catBox.repaint(); };
        preModel.click = [this](int i) { p.applyPreset(shown[i]); preModel.selected = i; preBox.repaint(); };
        catBox.setModel(&catModel); preBox.setModel(&preModel);
        catBox.setBounds(19, 233, 362, 290); preBox.setBounds(19, 535, 362, 217);
        catBox.setRowHeight(35); preBox.setRowHeight(38);
        addAndMakeVisible(catBox); addAndMakeVisible(preBox);

        addAndMakeVisible(keyboard); keyboard.setBounds(444, 813, 1004, 124);
        keyboard.setAvailableRange(36, 96); keyboard.setKeyWidth(1004.f / 36.f); keyboard.setScrollButtonsVisible(false);
        filter(); setSize(1536, 1024); startTimerHz(30);
    }
    ~Canvas() override { catBox.setModel(nullptr); preBox.setModel(nullptr); setLookAndFeel(nullptr); }

    void filter() {
        shown.clear(); preModel.items.clear(); preModel.selected = -1;
        const auto q = search.getText();
        for (int i = 0; i < numCats * perCat; ++i)
            if (q.isEmpty() ? i / perCat == catModel.selected : presetName(i).containsIgnoreCase(q)) {
                if (i == p.preset) preModel.selected = shown.size();
                shown.add(i); preModel.items.add(presetName(i));
            }
        preBox.updateContent(); preBox.repaint();
    }
    void showTab(int t) {
        info.setVisible(t > 0); pattern.setVisible(t == 2); dyn.setVisible(t == 3);
        info.setText(t == 1 ? "PRESETS: elige una carpeta o busca a la izquierda"
                   : t == 2 ? "PATTERNS: mantén un acorde en tu teclado" : "FX: dinámica de velocidad", dontSendNotification);
        if (t == 1) search.grabKeyboardFocus();
    }
    void timerCallback() override {
        const int a = (int) p.state.getRawParameterValue("art")->load();
        for (int i = 0; i < 4; ++i) arts[i].setToggleState(i == a, dontSendNotification);
        meter = jmax(p.level.load(), meter * .85f); repaint(1468, 815, 40, 112);
    }
    void paint(Graphics& g) override {
        g.drawImage(bg, getLocalBounds().toFloat());
        g.setColour(Colours::black); g.fillRect(1470, 818, 34, 105);
        const int lit = (int) (jlimit(0.f, 1.f, meter) * 15);
        for (int i = 0; i < 15; ++i) {
            g.setColour(i < lit ? (i > 11 ? gold : Colours::limegreen) : Colour(0xff252525));
            g.fillRect(1472, 916 - i * 7, 30, 5);
        }
    }
};

struct Editor : AudioProcessorEditor {
    Canvas canvas;
    Editor(Processor& p) : AudioProcessorEditor(p), canvas(p) {
        addAndMakeVisible(canvas); setResizable(true, true);
        setResizeLimits(768, 512, 1536, 1024); getConstrainer()->setFixedAspectRatio(1.5);
        setSize(1152, 768);
    }
    void resized() override { canvas.setTransform(AffineTransform::scale((float) getWidth() / 1536.f)); }
};

AudioProcessorEditor* Processor::createEditor() { return new Editor(*this); }
AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Processor(); }
