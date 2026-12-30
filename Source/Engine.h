#pragma once
#include <vector>
#include <cmath>
#include <algorithm>

struct Settings {
    bool resample=false, reverse=false, loop=false, half=false, trig=false, glitch=false,
         sat=false, filter=false, tape=false, stop=false, delay=false;
    int division=2, trigDiv=4, filterType=0;
    float resPitch=0, trigDepth=1, glitchAmt=0.4f, drive=12, cutoff=2000, reso=0.3f,
          noise=0.1f, wow=0.3f, flutter=0.2f, stopTime=1, dlyFb=0.4f, dlyMix=0.3f;
};

// Click-free on/off
struct Fade {
    float g=0, step=0.005f;
    float next(bool on){ g = std::clamp(g + (on?step:-step), 0.f, 1.f); return g; }
};

struct Ring {
    std::vector<float> d[2]; int w=0, n=1;
    void prepare(int size){ n=size; w=0; for(auto& c:d) c.assign(n,0.f); }
    void push(float l,float r){ w=(w+1)%n; d[0][w]=l; d[1][w]=r; }
    float read(int c,double delay) const {
        delay = std::clamp(delay, 0.0, double(n-2));
        double p = w - delay; while(p<0) p+=n;
        int i=int(p); float f=float(p-i);
        return d[c][i%n]*(1-f) + d[c][(i+1)%n]*f;
    }
};

class Engine {
public:
    void prepare(double sampleRate){
        sr=sampleRate; int size=int(sr*16);
        hist.prepare(size); tapeBuf.prepare(size); dly.prepare(int(sr*4));
        for(auto* v:{&loopBuf[0],&loopBuf[1],&cap[0],&cap[1]}) v->assign(size,0.f);
        for(Fade* f:{&fRes,&fRev,&fLoop,&fHalf,&fTrig,&fGl,&fSat,&fFil,&fTape,&fDly}){ f->g=0; f->step=float(1.0/(0.005*sr)); }
        count=0; loopLen=0; capLen=capPos=0; capPlay=0; speed=1; lag=0; trigSmooth=1;
        wasLoop=wasRes=false; glMode=0; ic1[0]=ic1[1]=ic2[0]=ic2[1]=0;
    }

    void process(float& L,float& R,const Settings& s,double bpm){
        const double beat = sr*60.0/std::clamp(bpm,40.0,300.0);
        static const double divs[] = {4,2,1,0.5,0.25,0.125}; // beats: 1 bar..1/32
        const int len = std::min(int(beat*divs[s.division]), hist.n/3);
        const int pos = int(count % len);
        const float edge = std::min(1.f, std::min(pos, len-1-pos)/float(0.004*sr));
        hist.push(L,R);
        float x[2]={L,R};

        // REVERSE: previous slice played backwards
        float g=fRev.next(s.reverse);
        if(g>0) for(int c=0;c<2;++c) x[c]+=(hist.read(c,2.0*pos+1)*edge - x[c])*g;

        // HALFTIME: current slice at half speed
        g=fHalf.next(s.half);
        if(g>0) for(int c=0;c<2;++c) x[c]+=(hist.read(c,pos*0.5)*edge - x[c])*g;

        // LOOP: freeze the last slice
        if(s.loop && !wasLoop){
            loopLen=len; loopPos=0;
            for(int i=0;i<len;++i) for(int c=0;c<2;++c) loopBuf[c][i]=hist.read(c,len-1-i);
        }
        wasLoop=s.loop;
        g=fLoop.next(s.loop);
        if(g>0 && loopLen>0){
            float e=std::min(1.f, std::min(loopPos,loopLen-1-loopPos)/float(0.004*sr));
            for(int c=0;c<2;++c) x[c]+=(loopBuf[c][loopPos]*e - x[c])*g;
            loopPos=(loopPos+1)%loopLen;
        }

        // GLITCH: random event on each 1/16
        const int step=std::max(1,int(beat*0.25)), sp=int(count%step);
        if(sp==0) glMode = (rnd() < s.glitchAmt) ? 1+int(rnd()*3.999f) : 0;
        g=fGl.next(s.glitch);
        if(g>0 && glMode>0){
            float e=std::min(1.f, std::min(sp,step-1-sp)/float(0.002*sr));
            int slice=std::max(1,step/4);
            for(int c=0;c<2;++c){
                float y=0;
                if(glMode==1) y=hist.read(c, (sp/slice)*slice);   // stutter
                if(glMode==2) y=hist.read(c, 2.0*sp+1);           // reverse
                if(glMode==3) y=hist.read(c, sp*0.5);             // pitch down
                x[c]+=(y*e - x[c])*g;                             // 4 = mute
            }
        }

        // TRIGGER: tempo-synced gate
        const int tl=std::max(1,int(beat*divs[s.trigDiv]));
        float gate=(count%tl) < tl/2 ? 1.f : 1.f-s.trigDepth;
        trigSmooth+=(gate-trigSmooth)*float(1.0-std::exp(-1.0/(0.002*sr)));
        g=fTrig.next(s.trig);
        for(float& v:x) v*=1+(trigSmooth-1)*g;

        // SATURATION
        g=fSat.next(s.sat);
        float k=std::pow(10.f,s.drive/20.f);
        for(float& v:x) v+=(std::tanh(v*k)/std::tanh(k)*0.8f - v)*g;

        // FILTER (state variable: LP, HP, BP)
        g=fFil.next(s.filter);
        {
            float a=std::tan(3.14159265f*std::min(s.cutoff,float(sr*0.45))/float(sr));
            float q=2.f-1.9f*s.reso, a1=1/(1+a*(a+q)), a2=a*a1, a3=a*a2;
            for(int c=0;c<2;++c){
                float v3=x[c]-ic2[c], v1=a1*ic1[c]+a2*v3, v2=ic2[c]+a2*ic1[c]+a3*v3;
                ic1[c]=2*v1-ic1[c]; ic2[c]=2*v2-ic2[c];
                float y = s.filterType==0 ? v2 : s.filterType==1 ? x[c]-q*v1-v2 : v1;
                x[c]+=(y-x[c])*g;
            }
        }

        // TAPE: wow, flutter, noise, tape stop
        tapeBuf.push(x[0],x[1]);
        double delta=1.0/(std::max(0.05f,s.stopTime)*sr);
        if(s.stop) speed=std::max(0.0,speed-delta);
        else if(speed<1) speed=std::min(1.0,speed+delta*4);
        lag+=1.0-speed;
        if(!s.stop && speed>=1) lag*=0.999;   // glide back to live
        lag=std::min(lag,double(tapeBuf.n/2));
        g=fTape.next(s.tape);
        const double tau=6.283185307;
        wowPh=std::fmod(wowPh+0.6/sr,1.0); flPh=std::fmod(flPh+8.0/sr,1.0);
        double mod=g*sr*(s.wow*0.004*(1+std::sin(tau*wowPh)) + s.flutter*0.0006*(1+std::sin(tau*flPh)));
        float vol=float(std::min(1.0,speed*5));
        float hiss=(rnd()*2-1)*s.noise*0.03f*g;
        for(int c=0;c<2;++c) x[c]=tapeBuf.read(c,mod+lag)*vol + hiss;

        // DELAY synced to Division
        int dl=std::min(len,dly.n-2);
        g=fDly.next(s.delay);
        float e0=dly.read(0,dl-1), e1=dly.read(1,dl-1);
        dly.push(x[0]*g+e0*s.dlyFb, x[1]*g+e1*s.dlyFb);
        x[0]+=e0*s.dlyMix*g; x[1]+=e1*s.dlyMix*g;

        // RESAMPLER: record one slice of the processed output, replay it repitched
        if(s.resample && !wasRes){ capLen=len; capPos=0; capPlay=0; }
        wasRes=s.resample;
        g=fRes.next(s.resample);
        if(s.resample && capPos<capLen){
            for(int c=0;c<2;++c) cap[c][capPos]=x[c];
            ++capPos;
        } else if(g>0 && capLen>1){
            int i=int(capPlay); float f=float(capPlay-i);
            float e=float(std::min(1.0, std::min(capPlay,capLen-1-capPlay)/(0.004*sr)));
            e=std::max(0.f,e);
            for(int c=0;c<2;++c){
                float y=cap[c][i]*(1-f)+cap[c][(i+1)%capLen]*f;
                x[c]+=(y*e-x[c])*g;
            }
            capPlay=std::fmod(capPlay+std::pow(2.0,s.resPitch/12.0),double(capLen));
        }
        L=x[0]; R=x[1]; ++count;
    }
private:
    float rnd(){ seed=seed*1664525u+1013904223u; return (seed>>8)/16777216.f; }
    double sr=44100, speed=1, lag=0, capPlay=0, wowPh=0, flPh=0;
    long long count=0; unsigned seed=1;
    int loopLen=0, loopPos=0, capLen=0, capPos=0, glMode=0;
    bool wasLoop=false, wasRes=false;
    float trigSmooth=1, ic1[2]{}, ic2[2]{};
    Ring hist, tapeBuf, dly;
    std::vector<float> loopBuf[2], cap[2];
    Fade fRes,fRev,fLoop,fHalf,fTrig,fGl,fSat,fFil,fTape,fDly;
};
