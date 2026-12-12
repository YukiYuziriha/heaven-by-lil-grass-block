#include "autotalent-0.2/autotalent.c"
__declspec(dllexport) void talent(float*x,float*y,int n,float s){
 float v[32]={440};
 for(int i=3;i<=15;i++)v[i]=1;
 v[16]=s;v[26]=1;
 LADSPA_Handle h=instantiateAutotalent(NULL,48000);
 for(int i=0;i<32;i++)connectPortToAutotalent(h,i,i==29?x:i==30?y:v+i);
 runAutotalent(h,n);
 cleanupAutotalent(h);
}
