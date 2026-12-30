#include <juce_audio_utils/juce_audio_utils.h>
#include "Engine.h"

using APVTS = juce::AudioProcessorValueTreeState;

static APVTS::ParameterLayout layout() {
    APVTS::ParameterLayout p;
    auto b=[&](const char* id,const char* n){ p.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{id,1},n,false)); };
    auto f=[&](const char* id,const char* n,float lo,float hi,float def,float skew=1.f){
        p.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{id,1},n,juce::NormalisableRange<float>(lo,hi,0.f,skew),def)); };
    auto c=[&](const char* id,const char* n,juce::StringArray items,int def){
        p.add(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID{id,1},n,items,def)); };
    juce::StringArray d{"1 bar","1/2","1/4","1/8","1/16","1/32"};
    c("div","Division (loop, reverse, half, delay, resample)",d,2);
    b("resample","Resampler ON"); f("resPitch","Resampler pitch (st)",-12,12,0);
    b("reverse","Reverse ON"); b("loop","Loop ON"); b("half","Halftime ON");
    b("trig","Trigger ON"); c("trigDiv","Trigger rate",d,4); f("trigDepth","Trigger depth",0,1,1);
    b("glitch","Glitch ON"); f("glitchAmt","Glitch amount",0,1,0.4f);
    b("sat","Saturation ON"); f("drive","Saturation drive (dB)",0,36,12);
    b("filter","Filter ON"); c("filterType","Filter type",{"Low pass","High pass","Band pass"},0);
    f("cutoff","Filter cutoff (Hz)",20,20000,2000,0.25f); f("reso","Filter resonance",0,1,0.3f);
    b("tape","Tape ON"); f("noise","Tape noise",0,1,0.1f); f("wow","Tape wow",0,1,0.3f);
    f("flutter","Tape flutter",0,1,0.2f); b("stop","Tape STOP"); f("stopTime","Tape stop time (s)",0.1f,4,1);
    b("delay","Delay ON"); f("dlyFb","Delay feedback",0,0.9f,0.4f); f("dlyMix","Delay mix",0,1,0.3f);
    b("reverb","Reverb ON"); f("room","Reverb size",0,1,0.5f); f("revMix","Reverb mix",0,1,0.25f);
    f("out","Output (dB)",-24,12,0);
    return p;
}

class MultiFX : public juce::AudioProcessor {
public:
    MultiFX() : AudioProcessor(BusesProperties().withInput("In",juce::AudioChannelSet::stereo(),true)
                                                 .withOutput("Out",juce::AudioChannelSet::stereo(),true)),
                state(*this,nullptr,"STATE",layout()) {}
    void prepareToPlay(double sr,int) override { engine.prepare(sr); reverb.setSampleRate(sr); reverb.reset(); }
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& l) const override {
        return l.getMainInputChannelSet()==juce::AudioChannelSet::stereo()
            && l.getMainOutputChannelSet()==juce::AudioChannelSet::stereo();
    }
    void processBlock(juce::AudioBuffer<float>& buf, juce::MidiBuffer&) override {
        juce::ScopedNoDenormals nd;
        auto v=[&](const char* id){ return state.getRawParameterValue(id)->load(); };
        auto on=[&](const char* id){ return v(id)>0.5f; };
        Settings s;
        s.resample=on("resample"); s.reverse=on("reverse"); s.loop=on("loop"); s.half=on("half");
        s.trig=on("trig"); s.glitch=on("glitch"); s.sat=on("sat"); s.filter=on("filter");
        s.tape=on("tape"); s.stop=on("stop"); s.delay=on("delay");
        s.division=int(v("div")); s.trigDiv=int(v("trigDiv")); s.filterType=int(v("filterType"));
        s.resPitch=v("resPitch"); s.trigDepth=v("trigDepth"); s.glitchAmt=v("glitchAmt"); s.drive=v("drive");
        s.cutoff=v("cutoff"); s.reso=v("reso"); s.noise=v("noise"); s.wow=v("wow"); s.flutter=v("flutter");
        s.stopTime=v("stopTime"); s.dlyFb=v("dlyFb"); s.dlyMix=v("dlyMix");
        double bpm=120;
        if(auto* ph=getPlayHead()) if(auto pos=ph->getPosition()) if(auto t=pos->getBpm()) bpm=*t;
        auto* L=buf.getWritePointer(0); auto* R=buf.getWritePointer(1);
        for(int i=0;i<buf.getNumSamples();++i) engine.process(L[i],R[i],s,bpm);

        juce::Reverb::Parameters rp;
        bool rev=on("reverb");
        rp.roomSize=v("room"); rp.wetLevel=rev?v("revMix"):0.f; rp.dryLevel=rev?0.5f*(1-v("revMix")*0.5f):0.5f;
        reverb.setParameters(rp);
        reverb.processStereo(L,R,buf.getNumSamples());
        buf.applyGain(juce::Decibels::decibelsToGain(v("out")));
    }
    juce::AudioProcessorEditor* createEditor() override {
        auto* e=new juce::GenericAudioProcessorEditor(*this); e->setSize(560,720); return e; }
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "Trap MultiFX"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 5.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int,const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock& m) override {
        if(auto x=state.copyState().createXml()) copyXmlToBinary(*x,m); }
    void setStateInformation(const void* d,int n) override {
        if(auto x=getXmlFromBinary(d,n)) state.replaceState(juce::ValueTree::fromXml(*x)); }
private:
    APVTS state; Engine engine; juce::Reverb reverb;
};

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new MultiFX(); }
