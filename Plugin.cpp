#include <juce_audio_utils/juce_audio_utils.h>
#include "Tuner.h"
using namespace juce;

static const char* ids[]   = { "speed","amount","drive","lowcut","highcut","echo","reverb","gain","bass","mid","treble","time" };
static const char* names[] = { "Retune ms","Tune %","Drive %","Low Cut Hz","High Cut Hz","Echo %","Reverb %","Gain dB","Bass dB","Mid dB","Treble dB","Delay ms" };
static const float lo[] = { 0, 0, 0, 20, 2000, 0, 0, -24, -12, -12, -12, 50 };
static const float hi[] = { 200, 100, 100, 500, 20000, 100, 100, 12, 12, 12, 12, 600 };

struct Preset { const char* name; float v[12]; };
static const Preset presets[] = {
    { "Clean Tune",       { 30, 100,  0,  80, 20000, 12, 18,  0, 0, -1, 3, 250 } },
    { "Yeat Style",       {  0, 100, 45, 140, 14000, 15, 25, -3, 2, -2, 3, 300 } },
    { "Ken Carson Style", {  0, 100, 70, 180, 12000, 10, 15, -5, 4, -3, 2, 220 } },
    { "Juice WRLD Style", { 20, 100, 10, 100, 17000, 22, 28,  0, 1, 0, 2, 340 } },
    { "Lil Peep Style",   { 45,  90, 30, 150,  7000, 18, 55, -2, 2, 1, -3, 380 } },
};
static constexpr int numPresets = (int) std::size(presets);

class RapTune : public AudioProcessor {
public:
    RapTune() : AudioProcessor(BusesProperties().withInput("In", AudioChannelSet::stereo())
                                                .withOutput("Out", AudioChannelSet::stereo())),
                state(*this, nullptr, "S", layout()) {}

    static AudioProcessorValueTreeState::ParameterLayout layout() {
        AudioProcessorValueTreeState::ParameterLayout l;
        l.add(std::make_unique<AudioParameterChoice>(ParameterID{"key",1}, "Key",
              StringArray{"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"}, 0));
        l.add(std::make_unique<AudioParameterChoice>(ParameterID{"scale",1}, "Scale",
              StringArray{"Chromatisch","Dur","Moll"}, 2));
        for (int i = 0; i < 12; ++i)
            l.add(std::make_unique<AudioParameterFloat>(ParameterID{ids[i],1}, names[i],
                  NormalisableRange<float>(lo[i], hi[i], 0.1f), presets[0].v[i]));
        return l;
    }

    void prepareToPlay(double s, int) override {
        sr = s; tuner.prepare(s); setLatencySamples(tuner.latency());
        hp.reset(); lp.reset(); reverb.setSampleRate(s); reverb.reset();
        echo.assign((size_t) s, 0.f); e = 0; low.reset(); mid.reset(); high.reset();
    }
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& b) const override {
        auto out = b.getMainOutputChannelSet();
        return b.getMainInputChannelSet() == out
            && (out == AudioChannelSet::mono() || out == AudioChannelSet::stereo());
    }

    void processBlock(AudioBuffer<float>& b, MidiBuffer&) override {
        ScopedNoDenormals nd;
        const int n = b.getNumSamples(), ch = b.getNumChannels();
        auto p = [this](const char* id) { return state.getRawParameterValue(id)->load(); };
        int key = (int)p("key"), scale = (int)p("scale");
        float speed = p("speed"), amount = p("amount") * 0.01f, drive = p("drive") * 0.01f;
        float ec = p("echo") * 0.01f, rv = p("reverb") * 0.01f;
        float gain = Decibels::decibelsToGain(p("gain"));
        hp.setCoefficients(IIRCoefficients::makeHighPass(sr, p("lowcut")));
        lp.setCoefficients(IIRCoefficients::makeLowPass(sr, jmin((double)p("highcut"), sr * 0.45)));

        auto g2 = [&p](const char* id) { return Decibels::decibelsToGain(p(id)); };
        low.setCoefficients(IIRCoefficients::makeLowShelf(sr, 200.0, 0.707, g2("bass")));
        mid.setCoefficients(IIRCoefficients::makePeakFilter(sr, 1500.0, 0.8, g2("mid")));
        high.setCoefficients(IIRCoefficients::makeHighShelf(sr, 6000.0, 0.707, g2("treble")));
        const size_t len = echo.size();
        const size_t lag = jlimit((size_t) 1, len - 1, (size_t) (p("time") * 0.001 * sr));

        float* l = b.getWritePointer(0);
        float* r = ch > 1 ? b.getWritePointer(1) : nullptr;
        for (int i = 0; i < n; ++i) {
            float x = r ? 0.5f * (l[i] + r[i]) : l[i];
            x = tuner.process(x, key, scale, speed, amount);
            x = lp.processSingleSampleRaw(hp.processSingleSampleRaw(x));
            float g = 1.f + drive * 12.f;
            x = x * (1.f - drive) + drive * std::tanh(x * g) / std::sqrt(g) * 1.5f;
            x = high.processSingleSampleRaw(mid.processSingleSampleRaw(low.processSingleSampleRaw(x)));
            float d = echo[(e + len - lag) % len];
            echo[e] = x + d * 0.35f;
            e = (e + 1) % echo.size();
            l[i] = x + d * ec;
            if (r) r[i] = l[i];
        }
        Reverb::Parameters rp;
        rp.roomSize = 0.7f; rp.damping = 0.4f; rp.wetLevel = rv * 0.35f; rp.dryLevel = 0.5f; rp.width = 1.f;
        reverb.setParameters(rp);
        if (r) reverb.processStereo(l, r, n); else reverb.processMono(l, n);
        b.applyGain(gain);
    }

    void applyPreset(int i) {
        current = jlimit(0, numPresets - 1, i);
        for (int k = 0; k < 12; ++k) {
            auto* par = state.getParameter(ids[k]);
            par->setValueNotifyingHost(par->convertTo0to1(presets[current].v[k]));
        }
    }

    AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const String getName() const override { return "RapTune"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 3.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const String getProgramName(int) override { return {}; }
    void changeProgramName(int, const String&) override {}
    void getStateInformation(MemoryBlock& m) override {
        auto t = state.copyState(); t.setProperty("preset", current, nullptr);
        if (auto xml = t.createXml()) copyXmlToBinary(*xml, m);
    }
    void setStateInformation(const void* data, int size) override {
        if (auto xml = getXmlFromBinary(data, size)) {
            auto t = ValueTree::fromXml(*xml);
            current = t.getProperty("preset", 0);
            state.replaceState(t);
        }
    }

    AudioProcessorValueTreeState state;
    int current = 0;
private:
    Tuner tuner;
    IIRFilter hp, lp, low, mid, high;
    Reverb reverb;
    std::vector<float> echo;
    size_t e = 0;
    double sr = 44100.0;
};

struct PurpleLook : LookAndFeel_V4 {
    PurpleLook() {
        setColour(Label::textColourId, Colour(0xffd9c8ff));
        setColour(Slider::textBoxTextColourId, Colours::white);
        setColour(Slider::textBoxOutlineColourId, Colours::transparentBlack);
        setColour(ComboBox::backgroundColourId, Colour(0xff2d1752));
        setColour(ComboBox::outlineColourId, Colour(0xff8b5cf6));
        setColour(ComboBox::textColourId, Colours::white);
        setColour(ComboBox::arrowColourId, Colour(0xffc084fc));
        setColour(PopupMenu::backgroundColourId, Colour(0xff1f1038));
        setColour(PopupMenu::highlightedBackgroundColourId, Colour(0xff7c3aed));
    }
    void drawRotarySlider(Graphics& g, int x, int y, int w, int h, float pos,
                          float start, float end, Slider&) override {
        auto c = Rectangle<int>(x, y, w, h).toFloat().getCentre();
        float r = (float) jmin(w, h) * 0.5f - 6.f, angle = start + pos * (end - start);
        PathStrokeType stroke(5.f, PathStrokeType::curved, PathStrokeType::rounded);
        Path track, value;
        track.addCentredArc(c.x, c.y, r, r, 0.f, start, end, true);
        value.addCentredArc(c.x, c.y, r, r, 0.f, start, angle, true);
        g.setColour(Colour(0xff3b2566)); g.strokePath(track, stroke);
        g.setColour(Colour(0x55c084fc)); g.strokePath(value, PathStrokeType(10.f));
        g.setColour(Colour(0xffc084fc)); g.strokePath(value, stroke);
        float k = r - 9.f;
        g.setGradientFill(ColourGradient(Colour(0xff5b2fa8), c.x, c.y - k, Colour(0xff1d0d38), c.x, c.y + k, false));
        g.fillEllipse(c.x - k, c.y - k, k * 2.f, k * 2.f);
        auto tip = c.getPointOnCircumference(k - 5.f, angle);
        g.setColour(Colours::white); g.fillEllipse(tip.x - 3.f, tip.y - 3.f, 6.f, 6.f);
    }
};

class Editor : public AudioProcessorEditor, private Timer {
public:
    explicit Editor(RapTune& p) : AudioProcessorEditor(p), proc(p) {
        setLookAndFeel(&look);
        for (int i = 0; i < numPresets; ++i) {
            auto& b = button[i];
            b.setButtonText(String(presets[i].name).replace(" Style", "").replace(" Tune", ""));
            b.setClickingTogglesState(true);
            b.setRadioGroupId(1);
            b.setColour(TextButton::buttonColourId, Colour(0xff2d1752));
            b.setColour(TextButton::buttonOnColourId, Colour(0xff9333ea));
            b.setToggleState(i == proc.current, dontSendNotification);
            b.onClick = [this, i] {
                press[i] = 0.f; startTimerHz(30);
                if (button[i].getToggleState()) proc.applyPreset(i);
            };
            b.setAlpha(0.f); // Start unsichtbar, ploppt dann auf
            addAndMakeVisible(b);
        }
        const char* choiceIds[] = { "key", "scale" };
        for (int i = 0; i < 2; ++i) {
            auto* c = dynamic_cast<AudioParameterChoice*>(proc.state.getParameter(choiceIds[i]));
            box[i].addItemList(c->choices, 1);
            addAndMakeVisible(box[i]);
            boxAtt[i] = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(proc.state, choiceIds[i], box[i]);
        }
        static const char* shown[] = { "Retune", "St\xc3\xa4rke", "Verzerrung", "Tiefen-Filter",
                                       "H\xc3\xb6hen-Filter", "Delay", "Reverb", "Lautst\xc3\xa4rke",
                                       "Bass", "Mitten", "H\xc3\xb6hen", "Delay-Zeit" };
        static const char* units[] = { " ms", " %", " %", " Hz", " Hz", " %", " %", " dB", " dB", " dB", " dB", " ms" };
        for (int i = 0; i < 12; ++i) {
            knob[i].setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
            knob[i].setTextBoxStyle(Slider::TextBoxBelow, false, 90, 18);
            label[i].setText(String::fromUTF8(shown[i]), dontSendNotification);
            label[i].setJustificationType(Justification::centred);
            addAndMakeVisible(knob[i]); addAndMakeVisible(label[i]);
            att[i] = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(proc.state, ids[i], knob[i]);
            const char* unit = units[i];
            knob[i].textFromValueFunction = [unit](double v) { return String(roundToInt(v)) + unit; };
            knob[i].updateText();
        }
        for (int i = 0; i < 2; ++i)
            box[i].onChange = [this, i] { pulsing = i; pulse = 1.f; startTimerHz(30); };
        setSize(712, 500);
        startTimerHz(30);
    }
    ~Editor() override { setLookAndFeel(nullptr); }

    void paint(Graphics& g) override {
        g.fillAll(Colour(0xff140828));
        // Animierter Hintergrund: drei wandernde lila Lichtflecken
        const Colour glow[] = { Colour(0xaa7c3aed), Colour(0x88c026d3), Colour(0x886d28d9) };
        for (int i = 0; i < 3; ++i) {
            float t = phase * (0.5f + 0.2f * (float) i) + (float) i * 2.1f;
            float x = 356.f + 300.f * std::sin(t), y = 250.f + 200.f * std::cos(t * 0.8f);
            g.setGradientFill(ColourGradient(glow[i], x, y, glow[i].withAlpha(0.f), x + 280.f, y, true));
            g.fillAll();
        }
        g.setColour(Colours::white);
        g.setFont(Font(FontOptions(28.f, Font::bold)));
        g.drawText("RAPTUNE", 18, 16, 250, 34, Justification::centredLeft);
        static const char* titles[] = { "TUNE", "KLANG", "EQUALIZER", "EFFEKTE" };
        g.setFont(Font(FontOptions(15.f, Font::bold)));
        for (int c = 0; c < 4; ++c) {
            int x = 16 + c * 172;
            g.setColour(Colour(0x14ffffff));
            g.fillRoundedRectangle((float) x, 116.f, 164.f, 368.f, 14.f);
            g.setColour(Colour(0xffc084fc));
            g.drawText(titles[c], x, 122, 164, 22, Justification::centred);
        }
    }

    // Leuchtring, der nach einer Key-/Tonleiter-Wahl nach aussen verblasst
    void paintOverChildren(Graphics& g) override {
        if (pulse <= 0.f) return;
        g.setColour(Colour(0xffc084fc).withAlpha(pulse));
        g.drawRoundedRectangle(box[pulsing].getBounds().toFloat().expanded((1.f - pulse) * 10.f),
                               8.f, 1.f + 3.f * pulse);
    }

    void resized() override {
        box[0].setBounds(502, 18, 70, 30);
        box[1].setBounds(580, 18, 116, 30);
        for (int i = 0; i < numPresets; ++i) button[i].setBounds(16 + i * 137, 66, 132, 34);
        static const int order[12] = { 0, 1, 7, 2, 3, 4, 8, 9, 10, 5, 11, 6 };
        for (int n = 0; n < 12; ++n) {
            int i = order[n];
            int x = 16 + (n / 3) * 172, y = 150 + (n % 3) * 110;
            label[i].setBounds(x, y, 164, 18);
            knob[i].setBounds(x, y + 18, 164, 88);
        }
    }
private:
    void timerCallback() override {
        phase += 0.025f;
        pulse = jmax(0.f, pulse - 0.08f);
        age += 1.f / 30.f;
        for (int i = 0; i < numPresets; ++i) {
            press[i] = jmin(1.f, press[i] + 0.1f);
            // Aufploppen nacheinander (mit Ueberschwingen), Wackeln beim Klick
            float t = jlimit(0.f, 1.f, (age - (float) i * 0.08f) / 0.35f), u = t - 1.f;
            float pop = 1.f + 2.7f * u * u * u + 1.7f * u * u;
            float bounce = 1.f - 0.18f * (1.f - press[i]) * std::cos(press[i] * 9.f);
            float k = jmax(0.05f, pop * bounce);
            auto c = button[i].getBounds().toFloat().getCentre();
            button[i].setTransform(AffineTransform::scale(k, k, c.x, c.y));
            button[i].setAlpha(jmin(1.f, t * 3.f));
        }
        repaint();
    }
    float age = 0.f, phase = 0.f;
    float press[numPresets] = { 1.f, 1.f, 1.f, 1.f, 1.f };
    float pulse = 0.f;
    int pulsing = 0;
    PurpleLook look;
    RapTune& proc;
    TextButton button[numPresets];
    ComboBox box[2];
    Slider knob[12];
    Label label[12];
    std::unique_ptr<AudioProcessorValueTreeState::ComboBoxAttachment> boxAtt[2];
    std::unique_ptr<AudioProcessorValueTreeState::SliderAttachment> att[12];
};

AudioProcessorEditor* RapTune::createEditor() { return new Editor(*this); }
AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new RapTune(); }
