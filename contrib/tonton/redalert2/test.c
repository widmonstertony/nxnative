#include <assert.h>
#include <stdio.h>
#include "TTGesture.h"
typedef struct {
    int kind;
    float x, y;
} Entry;
static int n;
static Entry v[40];
static void capture(void *ctx, enum ra_pointer_event kind, float x, float y) {
    (void)ctx;
    assert(n < 40);
    v[n++] = (Entry){kind, x, y};
}
int main(void) {
    TTGesture g = {0};
#define F(id, a, x, y) ttFinger(&g, capture, 0, id, RA_##a, x, y)
#define clear()                                                                                          \
    do {                                                                                                 \
        ttCancel(&g, capture, 0);                                                                        \
        n = 0;                                                                                           \
    } while (0)
    F(1, BEGIN, 10, 10);
    F(1, MOVE, 12, 11);
    F(1, END, 12, 11);
    assert(n == 3 && v[1].kind == RA_LEFT_DOWN && v[2].kind == RA_LEFT_UP);
    clear();
    F(1, BEGIN, 10, 10);
    F(1, MOVE, 50, 50);
    F(2, BEGIN, 55, 55);
    F(2, END, 55, 55);
    F(1, END, 140, 150);
    assert(n == 5 && v[1].kind == RA_LEFT_DOWN && v[4].kind == RA_LEFT_UP && v[4].x == 140);
    clear();
    F(2, BEGIN, 100, 80);
    F(1, BEGIN, 200, 100);
    F(2, END, 100, 80);
    F(1, END, 200, 100);
    assert(n == 3 && v[1].kind == RA_RIGHT_DOWN && v[2].kind == RA_RIGHT_UP && v[1].x == 150 &&
           v[1].y == 90);
    clear();
    F(1, BEGIN, 100, 80);
    F(2, BEGIN, 200, 100);
    F(1, MOVE, 150, 80);
    assert(n == 0);
    F(2, MOVE, 250, 100);
    assert(n == 3 && v[1].kind == RA_RIGHT_DOWN && v[2].x == 200);
    F(2, END, 255, 100);
    F(1, END, 155, 80);
    assert(n == 5 && v[4].kind == RA_RIGHT_UP);
    clear();
    F(1, BEGIN, 20, 10);
    F(1, MOVE, 60, 60);
    ttCancel(&g, capture, 0);
    assert(n == 4 && v[3].kind == RA_LEFT_UP && v[3].x == 60);
    clear();
    F(1, BEGIN, 20, 10);
    F(2, BEGIN, 60, 10);
    F(1, MOVE, 40, 10);
    F(2, MOVE, 80, 10);
    ttCancel(&g, capture, 0);
    assert(n == 4 && v[3].kind == RA_RIGHT_UP);
    clear();
    F(1, BEGIN, 20, 10);
    F(2, BEGIN, 60, 10);
    F(1, MOVE, 0, 10);
    F(2, MOVE, 80, 10);
    F(1, END, 0, 10);
    F(2, END, 80, 10);
    assert(!n);
    clear();
    F(1, BEGIN, 20, 10);
    F(2, BEGIN, 60, 10);
    F(3, BEGIN, 80, 10);
    F(1, END, 20, 10);
    F(2, END, 60, 10);
    assert(!n);
    clear();
    puts("8 touch scenarios passed");
}
