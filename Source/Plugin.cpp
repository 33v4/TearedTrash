#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>
#include "BinaryData.h"
using namespace juce;
using APVTS = AudioProcessorValueTreeState;

static APVTS::ParameterLayout layout()
{
    APVTS::ParameterLayout l;
    auto f = [&](const String& id, const String& name, float lo, float hi, float def, float mid = 0) {
        NormalisableRange<float> r(lo, hi, 0.01f);
        if (mid > 0) r.setSkewForCentre(mid);
        l.add(std::make_unique<AudioParameterFloat>(ParameterID{id, 1}, name, r, def));
    };
    f("in", "Input dB", -24, 24, 0);       f("out", "Output dB", -24, 24, 0);    f("mix", "Mix %", 0, 100, 100);
    f("x1", "Low Split Hz", 60, 800, 200, 220);  f("x2", "High Split Hz", 1000, 10000, 2500, 3000);
    const char* band[] = {"Low", "Mid", "High"};
    for (int b = 0; b < 3; ++b) {
        const String n(b), p(band[b]);
        f("drive" + n, p + " Drive dB", 0, 36, b == 1 ? 12.0f : 6.0f);
        f("level" + n, p + " Level dB", -24, 12, 0);
        l.add(std::make_unique<AudioParameterChoice>(ParameterID{"type" + n, 1}, p + " Type",
              StringArray{"Warm", "Clip", "Fold", "Crush"}, 0));
    }
    f("chorus", "Chorus %", 0, 100, 0);    f("time", "Delay ms", 20, 1000, 300, 250);
    f("fb", "Feedback %", 0, 90, 35);      f("delay", "Delay %", 0, 100, 0);     f("verb", "Reverb %", 0, 100, 0);
    return l;
}

static float shape(float x, int type, float g)
{
    const float v = x * g;
    float y;
    if (type == 0)      y = std::tanh(v);
    else if (type == 1) y = jlimit(-1.0f, 1.0f, v);
    else if (type == 2) y = std::sin(v);
    else {              const float steps = jmax(3.0f, 48.0f / g);
                        y = std::round(jlimit(-1.0f, 1.0f, v) * steps) / steps; }
    return y / std::sqrt(g);   // tame the loudness jump as drive rises
}

class Trash : public AudioProcessor
{
public:
    APVTS apvts { *this, nullptr, "state", layout() };
    std::atomic<bool> playSound { false };

    Trash() : AudioProcessor(BusesProperties().withInput("In", AudioChannelSet::stereo(), true)
                                              .withOutput("Out", AudioChannelSet::stereo(), true))
    {
        MP3AudioFormat mp3;
        std::unique_ptr<AudioFormatReader> r(mp3.createReaderFor(
            new MemoryInputStream(BinaryData::shield_mp3, BinaryData::shield_mp3Size, false), true));
        if (r != nullptr) {
            sound.setSize(2, (int) jmin(r->lengthInSamples, (int64) 441000));
            r->read(&sound, 0, sound.getNumSamples(), 0, true, true);
            soundRate = r->sampleRate;
        }
    }

    bool isBusesLayoutSupported(const BusesLayout& b) const override
    {
        const auto o = b.getMainOutputChannelSet();
        return o == b.getMainInputChannelSet() && (o == AudioChannelSet::mono() || o == AudioChannelSet::stereo());
    }

    void prepareToPlay(double sr, int block) override
    {
        rate = sr; maxBlock = jmax(1, block);
        const auto ch = (uint32) jmax(1, getTotalNumOutputChannels());
        os = std::make_unique<dsp::Oversampling<float>>(ch, 2, dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, true, true);
        os->initProcessing((size_t) maxBlock);
        for (auto* f : { &split1, &split2, &allpass }) f->prepare({ sr * 4, (uint32) maxBlock * 4, ch });
        allpass.setType(dsp::LinkwitzRileyFilterType::allpass);
        const dsp::ProcessSpec spec { sr, (uint32) maxBlock, ch };
        dry.setWetMixProportion(p("mix") * 0.01f); dry.prepare(spec); chorus.prepare(spec); verb.prepare(spec);
        dry.setWetLatency(os->getLatencyInSamples());
        setLatencySamples(roundToInt(os->getLatencyInSamples()));
        chorus.setRate(0.8f); chorus.setDepth(0.3f); chorus.setCentreDelay(9.0f); chorus.setFeedback(0.1f);
        echo.setSize((int) ch, (int) (sr * 1.1) + 1); echo.clear(); echoPos = 0;
        delaySamples.reset(sr, 0.2); delaySamples.setCurrentAndTargetValue((float) (p("time") * 0.001 * sr));
        soundPos = -1;
    }
    void releaseResources() override {}

    void processBlock(AudioBuffer<float>& buf, MidiBuffer&) override
    {
        ScopedNoDenormals noDenormals;
        for (int c = getTotalNumInputChannels(); c < buf.getNumChannels(); ++c) buf.clear(c, 0, buf.getNumSamples());
        // Hosts such as FL can send odd block sizes, so work in chunks no larger than prepared.
        for (int start = 0; start < buf.getNumSamples(); start += maxBlock) {
            AudioBuffer<float> part(buf.getArrayOfWritePointers(), buf.getNumChannels(), start,
                                    jmin(maxBlock, buf.getNumSamples() - start));
            process(part);
        }
        addOpeningSound(buf);
    }

    AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const String getName() const override { return "TearedTrash"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 8.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const String getProgramName(int) override { return {}; }
    void changeProgramName(int, const String&) override {}
    void getStateInformation(MemoryBlock& m) override
    {
        if (auto x = apvts.copyState().createXml()) copyXmlToBinary(*x, m);
    }
    void setStateInformation(const void* d, int n) override
    {
        if (auto x = getXmlFromBinary(d, n)) apvts.replaceState(ValueTree::fromXml(*x));
    }

private:
    float p(const String& id) const { return apvts.getRawParameterValue(id)->load(); }

    void process(AudioBuffer<float>& buf)
    {
        const int n = buf.getNumSamples(), chans = buf.getNumChannels();
        dsp::AudioBlock<float> block(buf);
        dry.setWetMixProportion(p("mix") * 0.01f);
        dry.pushDrySamples(block);
        const float in = Decibels::decibelsToGain(p("in"));
        buf.applyGainRamp(0, n, lastIn, in); lastIn = in;

        split1.setCutoffFrequency(p("x1")); split2.setCutoffFrequency(p("x2")); allpass.setCutoffFrequency(p("x2"));
        int type[3]; float drive[3], level[3];
        for (int b = 0; b < 3; ++b) {
            type[b] = (int) p("type" + String(b));
            drive[b] = Decibels::decibelsToGain(p("drive" + String(b)));
            level[b] = Decibels::decibelsToGain(p("level" + String(b)));
        }
        auto up = os->processSamplesUp(block);
        for (int c = 0; c < chans; ++c) {
            auto* d = up.getChannelPointer((size_t) c);
            for (size_t i = 0; i < up.getNumSamples(); ++i) {
                float lo, rest, mid, hi;
                split1.processSample(c, d[i], lo, rest);
                split2.processSample(c, rest, mid, hi);
                lo = allpass.processSample(c, lo);    // keeps the three bands in phase
                d[i] = shape(lo, type[0], drive[0]) * level[0] + shape(mid, type[1], drive[1]) * level[1]
                     + shape(hi, type[2], drive[2]) * level[2];
            }
        }
        os->processSamplesDown(block);

        chorus.setMix(p("chorus") * 0.005f);
        chorus.process(dsp::ProcessContextReplacing<float>(block));

        delaySamples.setTargetValue((float) (p("time") * 0.001 * rate));
        const float fb = p("fb") * 0.01f, wet = p("delay") * 0.01f;
        const int len = echo.getNumSamples();
        for (int i = 0; i < n; ++i) {
            const float d = delaySamples.getNextValue();
            float rp = (float) echoPos - d; if (rp < 0) rp += (float) len;
            const int a = (int) rp % len, b = (a + 1) % len; const float fr = rp - std::floor(rp);
            for (int c = 0; c < chans; ++c) {
                const float e = echo.getSample(c, a) * (1 - fr) + echo.getSample(c, b) * fr;
                const float x = buf.getSample(c, i);
                echo.setSample(c, echoPos, x + e * fb);
                buf.setSample(c, i, x + e * wet);
            }
            echoPos = (echoPos + 1) % len;
        }

        const float v = p("verb") * 0.01f;
        dsp::Reverb::Parameters rv;
        rv.roomSize = 0.7f; rv.damping = 0.4f; rv.wetLevel = v * 0.35f; rv.dryLevel = 0.5f - v * 0.15f; rv.width = 1.0f;
        verb.setParameters(rv);   // JUCE scales dryLevel by 2
        verb.process(dsp::ProcessContextReplacing<float>(block));

        dry.mixWetSamples(block);
        const float out = Decibels::decibelsToGain(p("out"));
        buf.applyGainRamp(0, n, lastOut, out); lastOut = out;
    }

    void addOpeningSound(AudioBuffer<float>& buf)
    {
        if (playSound.exchange(false)) soundPos = 0;
        if (isNonRealtime()) soundPos = -1;           // never print it into a render
        for (int i = 0; soundPos >= 0 && i < buf.getNumSamples(); ++i) {
            const int a = (int) soundPos;
            if (a + 1 >= sound.getNumSamples()) { soundPos = -1; break; }
            const float fr = (float) (soundPos - a);
            for (int c = 0; c < buf.getNumChannels(); ++c)
                buf.addSample(c, i, 0.6f * (sound.getSample(c % 2, a) * (1 - fr) + sound.getSample(c % 2, a + 1) * fr));
            soundPos += soundRate / rate;
        }
    }

    dsp::LinkwitzRileyFilter<float> split1, split2, allpass;
    std::unique_ptr<dsp::Oversampling<float>> os;
    dsp::DryWetMixer<float> dry { 512 };
    dsp::Chorus<float> chorus;
    dsp::Reverb verb;
    AudioBuffer<float> echo, sound;
    SmoothedValue<float> delaySamples;
    double rate = 44100, soundRate = 44100, soundPos = -1;
    int maxBlock = 512, echoPos = 0;
    float lastIn = 1, lastOut = 1;
};

static const Colour navy(0xff0a1535), panel(0xff132455), cyan(0xff4fe3ff), blue(0xff2b7bff), ice(0xffe8f8ff);

struct Look : LookAndFeel_V4
{
    Look()
    {
        setColour(Slider::textBoxTextColourId, ice);  setColour(Slider::textBoxOutlineColourId, Colours::transparentBlack);
        setColour(ComboBox::backgroundColourId, navy); setColour(ComboBox::outlineColourId, blue);
        setColour(PopupMenu::backgroundColourId, navy); setColour(TextButton::buttonColourId, panel);
    }
    void drawRotarySlider(Graphics& g, int x, int y, int w, int h, float pos, float a0, float a1, Slider&) override
    {
        auto r = Rectangle<int>(x, y, w, h).toFloat().reduced(5);
        const float rad = jmin(r.getWidth(), r.getHeight()) * 0.5f, a = a0 + pos * (a1 - a0);
        const auto c = r.getCentre();
        auto arc = [&](float to, Colour col) {
            Path path; path.addCentredArc(c.x, c.y, rad, rad, 0, a0, to, true);
            g.setColour(col); g.strokePath(path, PathStrokeType(4.0f, PathStrokeType::curved, PathStrokeType::rounded));
        };
        arc(a1, navy); arc(a, cyan);
        g.setGradientFill(ColourGradient(blue, c.x, c.y - rad, navy, c.x, c.y + rad, false));
        g.fillEllipse(Rectangle<float>(rad * 1.4f, rad * 1.4f).withCentre(c));
        g.setColour(ice);
        g.drawLine({ c.getPointOnCircumference(rad * 0.25f, a), c.getPointOnCircumference(rad * 0.62f, a) }, 2.5f);
    }
};

struct Splash : Component, Timer
{
    Image img = ImageCache::getFromMemory(BinaryData::potion_png, BinaryData::potion_pngSize);
    int ticks = 0;
    void paint(Graphics& g) override
    {
        g.fillAll(navy.withAlpha(0.92f));
        const float s = 300.0f * jmin(1.0f, 0.6f + ticks * 0.06f);   // quick pop
        g.drawImage(img, getLocalBounds().toFloat().withSizeKeepingCentre(s, s));
    }
    void timerCallback() override
    {
        ++ticks; repaint();
        if (ticks > 45) Desktop::getInstance().getAnimator().fadeOut(this, 300), setVisible(false), stopTimer();
    }
    void mouseDown(const MouseEvent&) override { stopTimer(); setVisible(false); }
};

struct Editor : AudioProcessorEditor
{
    Look look;
    TextButton link1 { "@ch2ce" }, link2 { "@llosemynumber" };
    OwnedArray<Slider> knobs; OwnedArray<Label> names; OwnedArray<ComboBox> types;
    OwnedArray<APVTS::SliderAttachment> sa; OwnedArray<APVTS::ComboBoxAttachment> ca;
    Splash splash;

    Editor(Trash& t) : AudioProcessorEditor(t)
    {
        setLookAndFeel(&look);
        for (auto* b : { &link1, &link2 }) addAndMakeVisible(b);
        link1.onClick = [] { URL("https://www.instagram.com/ch2ce/").launchInDefaultBrowser(); };
        link2.onClick = [] { URL("https://www.instagram.com/llosemynumber/").launchInDefaultBrowser(); };
        auto knob = [&](const String& id, const String& name, int x, int y) {
            auto* s = knobs.add(new Slider(Slider::RotaryHorizontalVerticalDrag, Slider::TextBoxBelow));
            addAndMakeVisible(s); s->setTextBoxStyle(Slider::TextBoxBelow, false, 64, 16);
            s->setBounds(x, y + 14, 80, 88);
            sa.add(new APVTS::SliderAttachment(t.apvts, id, *s));
            s->setDoubleClickReturnValue(true, t.apvts.getParameter(id)->convertFrom0to1(t.apvts.getParameter(id)->getDefaultValue()));
            auto* l = names.add(new Label({}, name));
            l->setJustificationType(Justification::centred); l->setColour(Label::textColourId, cyan);
            addAndMakeVisible(l); l->setBounds(x, y, 80, 16);
        };
        for (int b = 0; b < 3; ++b) {
            const int x = 16 + b * 244;
            auto* c = types.add(new ComboBox());
            c->addItemList({ "Warm", "Clip", "Fold", "Crush" }, 1);
            addAndMakeVisible(c); c->setBounds(x + 55, 122, 130, 26);
            ca.add(new APVTS::ComboBoxAttachment(t.apvts, "type" + String(b), *c));
            knob("drive" + String(b), "Drive", x + 30, 156);
            knob("level" + String(b), "Level", x + 130, 156);
        }
        const char* ids[]  = { "in", "x1", "x2", "chorus", "time", "fb", "delay", "verb", "mix", "out" };
        const char* text[] = { "Input", "Low split", "High split", "Chorus", "Delay time", "Feedback", "Delay", "Reverb", "Mix", "Output" };
        for (int i = 0; i < 10; ++i) knob(ids[i], text[i], 10 + i * 74, 300);
        addAndMakeVisible(splash);
        setSize(760, 430);
        splash.startTimerHz(30);
        t.playSound = true;
    }
    ~Editor() override { setLookAndFeel(nullptr); }

    void paint(Graphics& g) override
    {
        g.setGradientFill(ColourGradient(Colour(0xff1d3f8f), 380, 0, navy, 380, 430, false));
        g.fillAll();
        Path shield;   // original crest behind the title
        shield.startNewSubPath(380, 10); shield.lineTo(424, 24); shield.quadraticTo(422, 82, 380, 108);
        shield.quadraticTo(338, 82, 336, 24); shield.closeSubPath();
        g.setColour(blue.withAlpha(0.5f)); g.fillPath(shield);
        g.setColour(cyan); g.strokePath(shield, PathStrokeType(2.0f));
        g.setColour(ice); g.setFont(Font(FontOptions(36.0f, Font::bold | Font::italic)));
        g.drawText("TEAREDTRASH", 230, 36, 300, 40, Justification::centred);
        g.setFont(Font(FontOptions(14.0f))); g.setColour(cyan);
        g.drawText("TearedTech", 600, 14, 144, 20, Justification::centredRight);
        const char* band[] = { "Low", "Mid", "High" };
        for (int b = 0; b < 3; ++b) {
            auto r = Rectangle<float>(16.0f + b * 244, 115, 240, 165);
            g.setColour(panel.withAlpha(0.85f)); g.fillRoundedRectangle(r, 14);
            g.setColour(blue); g.drawRoundedRectangle(r, 14, 1.5f);
            g.setColour(ice); g.drawText(band[b], (int) r.getX() + 12, 126, 44, 18, Justification::left);
        }
        g.setColour(panel.withAlpha(0.6f)); g.fillRoundedRectangle(8, 292, 744, 124, 14);
    }
    void resized() override
    {
        link1.setBounds(14, 14, 90, 26); link2.setBounds(110, 14, 130, 26);
        splash.setBounds(getLocalBounds());
    }
};

AudioProcessorEditor* Trash::createEditor() { return new Editor(*this); }
AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Trash(); }
