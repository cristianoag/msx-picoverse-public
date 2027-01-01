#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>
#include "sound.h"

// Run all four modes consecutively for the peak stress test. For balance,
// start each chip fresh and use distinct frequencies and FM instruments.
static double measure(int first, int count, int varied) {
    sms_sound s = {0};
    sn76489_t chip;
    sn76489_reset(&chip);
    sms_output(&s,&chip,0xf2,3);
    assert(s.control==0 && sms_sample(&s,&chip)==0);
    sms_output(&s,&chip,0x807e,0x8e);
    sms_output(&s,&chip,0xff7f,15);
    sms_output(&s,&chip,0x7d,0x90);
    assert(chip.period[0]==254 && chip.volume[0]==15);
    s.fm = OPLL_new(3579545,49716);
    assert(s.fm && !s.fm->conv);
    for (int ch=0;ch<9;ch++) {
        sms_output(&s,&chip,0xf0,0x30+ch);
        sms_output(&s,&chip,0xf1,varied ? (ch+1)*16 : 0x10);
        sms_output(&s,&chip,0xf0,0x10+ch);
        sms_output(&s,&chip,0xf1,varied ? 0x90+ch*12 : 0xb0);
        sms_output(&s,&chip,0xf0,0x20+ch);
        sms_output(&s,&chip,0xf1,0x18);
    }
    for (int ch=0;ch<3;ch++) {
        sms_output(&s,&chip,0x7f,0x8e + ch*32);
        sms_output(&s,&chip,0x7f,varied ? 10+ch*4 : 15);
        sms_output(&s,&chip,0x7f,0x90+ch*32);
    }
    sms_output(&s,&chip,0x7f,0xe4);
    sms_output(&s,&chip,0x7f,0xf0);
    double rms=0;
    for (int mode=first;mode<first+count;mode++) {
        sms_output(&s,&chip,0x12f2,mode);
        int peak=0;
        uint64_t energy=0;
        for (unsigned i=0;i<SN76489_RATE;i++) {
            int v=abs(sms_sample(&s,&chip));
            energy+=(uint64_t)v*v;
            if (v>peak) peak=v;
        }
        assert((mode==2)==(peak==0));
        if (mode==1 || mode==3) assert(peak<32767);
        rms=sqrt((double)energy/SN76489_RATE);
        printf("F2=%d peak=%d remaining=%d RMS=%.0f\n",mode,peak,32767-peak,rms);
    }
    OPLL_delete(s.fm);
    return rms;
}

int main(void) {
    assert(sms_mix_fm(1000,2000,1)==5000);
    assert(sms_mix_fm(1000,2000,3)==3500);
    assert(sms_mix_fm(-1000,5000,3)==0);
    for (int mode=1;mode<=3;mode+=2) {
        int last=0;
        for (int v=0;v<=32768;v++) {
            int out=sms_mix_fm(-v,-v,mode);
            assert(out<=last && out>-32767);
            if (v<32768) assert(sms_mix_fm(v,v,mode)==-out);
            last=out;
        }
    }
    measure(0,4,0);
    double psg=measure(0,1,1);
    double fm=measure(1,1,1);
    // Within 1 dB for the full-volume balance fixture.
    assert(fm>psg*0.8913 && fm<psg*1.1221);
}
