#include "../Source/Plugin.cpp"
#include <cstdio>
static int fails = 0;
static void check(bool ok, const String& what) { printf("%s %s\n", ok ? "PASS" : "FAIL", what.toRawUTF8()); fails += !ok; }

int main(int argc, char** argv)
{
    ScopedJuceInitialiser_GUI gui;
    for (double sr : { 44100.0, 48000.0, 96000.0 })
        for (int type = 0; type < 4; ++type) {
            Trash t; t.prepareToPlay(sr, 256);
            auto set = [&](const String& id, float v) { auto* q = t.apvts.getParameter(id); q->setValueNotifyingHost(q->convertTo0to1(v)); };
            for (int b = 0; b < 3; ++b) { set("type" + String(b), (float) type); set("drive" + String(b), 36); }
            set("chorus", 100); set("delay", 100); set("fb", 90); set("verb", 100);
            Random rnd(1); MidiBuffer midi; float peak = 0; bool finite = true;
            for (int k = 0; k < 400; ++k) {
                AudioBuffer<float> b(2, k % 7 == 0 ? 700 : 256);
                for (int c = 0; c < 2; ++c) for (int i = 0; i < b.getNumSamples(); ++i)
                    b.setSample(c, i, k < 200 ? rnd.nextFloat() * 2 - 1 : 0);
                t.processBlock(b, midi);
                for (int c = 0; c < 2; ++c) for (int i = 0; i < b.getNumSamples(); ++i) finite &= std::isfinite(b.getSample(c, i));
                peak = jmax(peak, b.getMagnitude(0, b.getNumSamples()));
            }
            check(finite && peak < 16, "stress sr=" + String(sr) + " type=" + String(type) + " peak=" + String(peak));
        }
    Trash t; t.prepareToPlay(48000, 512); MidiBuffer midi;
    auto* mix = t.apvts.getParameter("mix"); mix->setValueNotifyingHost(0);
    AudioBuffer<float> b(2, 512); for (int k = 0; k < 50; ++k) { b.clear(); t.processBlock(b, midi); }
    b.clear(); b.setSample(0, 0, 1.0f);
    t.processBlock(b, midi);
    int at = 0; for (int i = 0; i < 512; ++i) if (std::abs(b.getSample(0, i)) > std::abs(b.getSample(0, at))) at = i;
    check(std::abs(at - t.getLatencySamples()) <= 1, "dry latency " + String(at) + " reported " + String(t.getLatencySamples()));
    t.playSound = true; float peak = 0;
    for (int k = 0; k < 100; ++k) { b.clear(); t.processBlock(b, midi); peak = jmax(peak, b.getMagnitude(0, 512)); }
    check(peak > 0.05f, "opening sound plays, peak=" + String(peak));
    if (argc > 1) {
        std::unique_ptr<AudioProcessorEditor> e(t.createEditor());
        auto* ed = static_cast<Editor*>(e.get());
        auto save = [&](const char* name) {
            File f(File(argv[1]).getChildFile(name)); f.deleteFile(); FileOutputStream out(f);
            PNGImageFormat().writeImageToStream(ed->createComponentSnapshot(ed->getLocalBounds()), out);
        };
        mix->setValueNotifyingHost(1); MessageManager::getInstance()->runDispatchLoopUntil(100); ed->splash.ticks = 20; save("splash.png");
        ed->splash.setVisible(false); save("ui.png");
    }
    return fails;
}
