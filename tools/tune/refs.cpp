#include "fat/src/retuner.h"
extern "C" __declspec(dllexport) void fat(float*x,float*y,int n,float s){
 LV2AT::Retuner r(48000);
 for(int i=0;i<12;i++)r.set_notescale(i,0);
 r.set_refpitch(440);r.set_notebias(.2f);r.set_corrgain(1);r.set_corrfilt(s);
 r.process(n,x,y);
}
