/* Differential check of the player angle blend (SetOneObjectMotion in playpch.c, with AngZyxToYzx/AngYzxToZyx and the
 * njSinCos table from ps2_NaMath.c copied here). It runs every combination of "special" angles (multiples of 90 degrees and a
 * few others) twice: once with njSinCos returning -0.0 like the PC does, once with zeros unsigned like the EE's libm.
 * It prints how many blends end in another rotation (the same idea behind INI atan2_pos_zero=1).
 *   gcc -m32 -O2 -msse2 -mfpmath=sse -ffp-contract=off pc/tools/angle_blend_check.c -o angle_blend_check -lm && ./angle_blend_check
 * Result with gcc 13: 5971968 cases, 429407 differ (7.2%), 428689 of them by more than 11 degrees. */
#include <stdio.h>
#include <math.h>
#include <string.h>
static float T[16384];
static int norm;           /* 1: njSinCos never returns -0.0 */
static float nz(float v){ return (norm && v==0.0f) ? 0.0f : v; }
static void sc(int a,float*s,float*c){int i=a&16383;float ss,cc;
 if(a&0x4000){ss=T[16383-i];cc=T[i];if(a&0x8000)ss=-ss;else cc=-cc;}
 else{ss=T[i];cc=T[16383-i];if(a&0x8000){ss=-ss;cc=-cc;}}
 *s=nz(ss);*c=nz(cc);}
static void zyx2yzx(int*z,int*y){float s0,s1,s2,c0,c1,c2,b;sc(z[0],&s0,&c0);sc(z[1],&s1,&c1);sc(z[2],&s2,&c2);
 b=s2*s1;
 y[0]=10430.381f*atan2f((c2*s0)-(b*c0),(c2*c0)+(b*s0));
 y[1]=10430.381f*atan2f(s1,c2*c1);
 y[2]=10430.381f*asinf(s2*c1);}
static void yzx2zyx(int*y,int*z){float s0,s1,s2,c0,c1,c2,b;sc(y[0],&s0,&c0);sc(y[1],&s1,&c1);sc(y[2],&s2,&c2);
 b=s1*s2;
 z[0]=10430.381f*atan2f((c1*s0)+(b*c0),(c1*c0)-(b*s0));
 z[1]=10430.381f*asinf(s1*c2);
 z[2]=10430.381f*atan2f(s2,c1*c2);}
/* the blend of SetOneObjectMotion with explicit indices; returns result in out */
static void blend(int*cur,int*ang,int rate_num,int*out){
 int sum1;short dlt;int s[3]={cur[0],cur[1],cur[2]};int tmpS[3],tmpD[3];float rate;
 dlt=ang[0]-s[0]; if(dlt<0)sum1=-(dlt+(short)(dlt+32768)); else sum1=dlt+(short)(dlt+32768);
 dlt=ang[1]-s[1]; if(dlt<0)sum1-=dlt; else sum1+=dlt;
 dlt=ang[1]-(32768-s[1]); if(dlt<0)sum1+=dlt; else sum1-=dlt;
 dlt=ang[2]-s[2]; if(dlt<0)sum1-=dlt+(short)(dlt+32768); else sum1+=dlt+(short)(dlt+32768);
 if(sum1>0){s[0]=32768+s[0];s[1]=32768-s[1];s[2]=32768+s[2];}
 zyx2yzx(s,tmpS);zyx2yzx(ang,tmpD);
 rate=0.000015258789f*(65536-rate_num);
 tmpS[0]+=(int)(rate*(short)(tmpD[0]-tmpS[0]));
 tmpS[1]+=(int)(rate*(short)(tmpD[1]-tmpS[1]));
 tmpS[2]+=(int)(rate*(short)(tmpD[2]-tmpS[2]));
 yzx2zyx(tmpS,out);}
int main(void){
 for(int i=0;i<16384;i++)T[i]=sinf(0.0000958738f*i);
 int pts[]={0,0x4000,0x8000,0xC000,0x2000,0x1234,0x6000,0xA000,0xE000,0x0800,0x7FFF,0x4001};
 int n=sizeof pts/sizeof*pts, diff=0, tot=0, big=0;
 for(int a=0;a<n;a++)for(int b=0;b<n;b++)for(int c=0;c<n;c++)
 for(int d=0;d<n;d++)for(int e=0;e<n;e++)for(int f=0;f<n;f++){
  int cur[3]={pts[a],pts[b],pts[c]},ang[3]={pts[d],pts[e],pts[f]};int o1[3],o2[3];
  for(int r=16384;r<=49152;r+=32768){
   norm=0;blend(cur,ang,r,o1);norm=1;blend(cur,ang,r,o2);tot++;
   int dd=0;for(int k=0;k<3;k++){int x=(short)(o1[k]-o2[k]); if(x<0)x=-x; if(x>dd)dd=x;}
   if(dd){diff++; if(dd>2048)big++;}
  }}
 printf("casos %d, distintos %d (%.1f%%), con diferencia > 2048 (11 grados): %d\n",tot,diff,100.0*diff/tot,big);
 return 0;}
