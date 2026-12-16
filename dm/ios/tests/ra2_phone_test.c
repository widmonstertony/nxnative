#include "TTGesture.h"
#include "TTViewport.h"
#include <assert.h>
#include <stdio.h>
static int dn,up,ln;
static float x,y;
static TTZoom z={1,0,0};
static void sample(void *ctx,enum ra_pointer_event e,float a,float b){
 (void)ctx;x=a;y=b;
 if(e==RA_RIGHT_DOWN)dn++;
 if(e==RA_RIGHT_UP)up++;
 if(e==RA_LEFT_DOWN)ln++;
}
#define F(i,p,x,y) ttFinger(&g,sample,NULL,i,RA_##p,x,y)
static void zoom(float r,float a,float b){ttMagnify(&z,r,a,b);}
int main(void){
 TTGesture g={.width=950,.height=670,.zoom=zoom};
 F(1,BEGIN,300,300); F(2,BEGIN,500,300);
 F(1,MOVE,350,300); F(2,MOVE,550,300);
 assert(dn==1 && x==411 && y==300 && z.factor==1);
 F(1,MOVE,610,595); F(2,MOVE,810,595);
 assert(hypotf(x-400,y-300)<17.61f);
 ttRestPan(&g,sample,NULL);assert(x==400 && y==300);
 F(2,END,810,595); F(1,END,610,595); assert(dn==1 && up==1 && ln==0);
 g=(TTGesture){.width=950,.height=670,.zoom=zoom};
 F(1,BEGIN,300,300); F(2,BEGIN,500,300);
 F(1,MOVE,250,300); F(2,MOVE,550,300);
 assert(z.factor==1.5f && dn==1 && ln==0);
 F(2,MOVE,480,300); F(1,MOVE,320,300);
 assert(z.factor==1 && z.x==0 && z.y==0);
 F(1,END,320,300); F(2,END,480,300);
 assert(dn==1 && up==1 && ln==0);
 ttMagnify(&z,4,.5f,.5f);assert(z.factor==2.25f);
 assert(fabsf((.5f-z.x)/z.factor-.5f)<.001f);
 assert(ttWindowPoint(320,640,88,2676,2853,951)==475);
 assert(ttWindowPoint(240,480,0,2007,2007,669)==334);
 puts("phone pan, clamp, idle, release, pinch in/out, no click, focus and Retina roundtrip passed");
}
