#pragma once
#include <math.h>
typedef struct {float factor,x,y;} TTZoom;
static inline float ttLimit(float x,float lo,float hi){return fmaxf(lo,fminf(hi,x));}
static inline void ttMagnify(TTZoom *z,float ratio,float x,float y){
 if(!isfinite(ratio)||ratio<=0||!isfinite(x)||!isfinite(y))return;
 float old=fmaxf(z->factor,1), next=ttLimit(old*ratio,1,2.25f);
 if(next<=1.001f){*z=(TTZoom){1,0,0};return;}
 z->x=ttLimit(x-(x-z->x)*next/old,1-next,0);
 z->y=ttLimit(y-(y-z->y)*next/old,1-next,0);
 z->factor=next;
}
static inline int ttWindowPoint(int game,int size,int offset,int extent,int pixels,int points){
 if(size<=0||pixels<=0||points<=0)return 0;
 return (int)ttLimit((offset+(float)game*extent/size)*points/pixels,0,points-1);
}
