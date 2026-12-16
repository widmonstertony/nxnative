#pragma once
#include "TouchPointer.h"
#include <math.h>

// Positions are in AppKit or UIKit points. SDL applies the renderer scale and letterboxing once.
typedef struct {
    ra_touch_pointer pointer;
    float x[2], y[2], anchorX, anchorY, lastX, lastY;
    unsigned panning, blocked, pinching;
    float width,height,originX,originY,span;
    void (*zoom)(float ratio,float x,float y);
} TTGesture;
static void ttCancel(TTGesture *g, ra_pointer_emit emit, void *ctx) {
    if (g->panning) {
        emit(ctx, RA_RIGHT_UP, g->lastX, g->lastY);
        if(g->width>0) emit(ctx, RA_POINTER_MOVE,g->originX,g->originY);
    }
    if (g->pointer.drag)
        emit(ctx, RA_LEFT_UP, g->x[0], g->y[0]);
    *g = (TTGesture){0};
}
static inline void ttRestPan(TTGesture *g,ra_pointer_emit emit,void *ctx){
    if(!g->panning || g->width<=0)return;
    g->anchorX=(g->x[0]+g->x[1])/2;
    g->anchorY=(g->y[0]+g->y[1])/2;
    g->lastX=g->originX;g->lastY=g->originY;
    emit(ctx,RA_POINTER_MOVE,g->lastX,g->lastY);
}
static void ttFinger(TTGesture *g, ra_pointer_emit emit, void *ctx, uintptr_t id,
                     enum ra_touch_phase phase, float x, float y) {
    if (phase == RA_CANCEL) {
        ttCancel(g, emit, ctx);
        return;
    }
    // After a pan, wait for AppKit to reset the recognizer before accepting another press.
    if (g->blocked || !id || !isfinite(x) || !isfinite(y))
        return;
    ra_touch_pointer *p = &g->pointer;
    if (phase == RA_BEGIN) {
        if (p->drag || p->first == id || p->second == id)
            return;
        if (p->chord) {
            ttCancel(g, emit, ctx);
            g->blocked = 1;
            return;
        }
        int k = !!p->first;
        g->x[k] = x;
        g->y[k] = y;
        ra_touch_update(p, emit, ctx, id, phase, x, y);
        if (p->chord) {
            g->anchorX = (g->x[0] + x) / 2;
            g->anchorY = (g->y[0] + y) / 2;
        }
        return;
    }
    if (id != p->first && id != p->second)
        return;
    int k = id == p->second;
    g->x[k] = x;
    g->y[k] = y;
    if (p->chord && p->first && p->second) {
        float cx = (g->x[0] + g->x[1]) / 2, cy = (g->y[0] + g->y[1]) / 2;
        float dx = cx - g->anchorX, dy = cy - g->anchorY;
        // Both contacts must travel together. A pinch must not press the right button.
        float dot = (g->x[0] - p->x) * (g->x[1] - p->x2) + (g->y[0] - p->y) * (g->y[1] - p->y2);
        if(g->width>0 && g->height>0){
            float initial=hypotf(p->x-p->x2,p->y-p->y2);
            float span=hypotf(g->x[0]-g->x[1],g->y[0]-g->y[1]);
            float distance=hypotf(dx,dy);
            // Wait until both contacts move or their separation dominates the translation.
            if(!g->panning && !g->pinching && phase==RA_MOVE && initial>=16 &&
               fabsf(span-initial)>=10 && (dot<0 || fabsf(span-initial)>2.2f*distance)) {
                g->pinching=1;g->span=initial;
            }
            if(g->pinching){
                if(phase==RA_END){ttCancel(g,emit,ctx);g->blocked=1;return;}
                if(g->zoom && g->span>=8 && span>=8)g->zoom(span/g->span,cx/g->width,cy/g->height);
                g->span=fmaxf(8,span);
                return;
            }
            if(!g->panning && phase==RA_MOVE && distance>=12 && dot>0 && fabsf(span-initial)<distance){
                g->panning=1;
                // Keep the pointer off the edge-scroll zones, including letterbox bars.
                g->originX=fmaxf(.22f*g->width,fminf(g->anchorX,.78f*g->width));
                g->originY=fmaxf(.18f*g->height,fminf(g->anchorY,.82f*g->height));
                emit(ctx,RA_POINTER_MOVE,g->originX,g->originY);
                emit(ctx,RA_RIGHT_DOWN,g->originX,g->originY);
            }
            if(g->panning){
                if(phase==RA_END){ttCancel(g,emit,ctx);g->blocked=1;return;}
                // Reduce the right-drag deflection, slide its origin at saturation.
                const float maxTravel=80;
                float scale=.22f;
                if(distance>maxTravel){
                    float f=maxTravel/distance;
                    g->anchorX+=dx*(1-f);g->anchorY+=dy*(1-f);
                    scale*=f;
                }
                g->lastX=g->originX+dx*scale;g->lastY=g->originY+dy*scale;
                emit(ctx,RA_POINTER_MOVE,g->lastX,g->lastY);
                return;
            }
            ra_touch_update(p,emit,ctx,id,phase,x,y);
            return;
        }
        if (!g->panning && phase == RA_MOVE && dx * dx + dy * dy >= 100 && dot > 0) {
            g->panning = 1;
            emit(ctx, RA_POINTER_MOVE, g->anchorX, g->anchorY);
            emit(ctx, RA_RIGHT_DOWN, g->anchorX, g->anchorY);
        }
        if (g->panning) {
            emit(ctx, RA_POINTER_MOVE, cx, cy);
            g->lastX = cx;
            g->lastY = cy;
            if (phase == RA_END) {
                ttCancel(g, emit, ctx);
                g->blocked = 1;
            }
            return;
        }
    }
    ra_touch_update(p, emit, ctx, id, phase, x, y);
}
