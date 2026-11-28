#include "msxrt.h"
#include <string.h>
#include <strings.h>

static const struct { const char *n; int row, bit; } K[] = {
    {"0",0,0},{"1",0,1},{"2",0,2},{"3",0,3},{"4",0,4},{"5",0,5},{"6",0,6},{"7",0,7},
    {"8",1,0},{"9",1,1},{"-",1,2},{"=",1,3},{"\\",1,4},{"[",1,5},{"]",1,6},{";",1,7},
    {"'",2,0},{"`",2,1},{",",2,2},{".",2,3},{"/",2,4},{"dead",2,5},{"a",2,6},{"b",2,7},
    {"c",3,0},{"d",3,1},{"e",3,2},{"f",3,3},{"g",3,4},{"h",3,5},{"i",3,6},{"j",3,7},
    {"k",4,0},{"l",4,1},{"m",4,2},{"n",4,3},{"o",4,4},{"p",4,5},{"q",4,6},{"r",4,7},
    {"s",5,0},{"t",5,1},{"u",5,2},{"v",5,3},{"w",5,4},{"x",5,5},{"y",5,6},{"z",5,7},
    {"shift",6,0},{"ctrl",6,1},{"graph",6,2},{"caps",6,3},{"code",6,4},{"f1",6,5},{"f2",6,6},{"f3",6,7},
    {"f4",7,0},{"f5",7,1},{"esc",7,2},{"tab",7,3},{"stop",7,4},{"bs",7,5},{"select",7,6},{"return",7,7},
    {"space",8,0},{"home",8,1},{"ins",8,2},{"del",8,3},{"left",8,4},{"up",8,5},{"down",8,6},{"right",8,7},
};
static const char *J[] = {"joy_up","joy_down","joy_left","joy_right","joy_a","joy_b"};

int msx_key_by_name(const char *name, int *row, int *bit) {
    for (unsigned i = 0; i < sizeof K / sizeof *K; i++)
        if (!strcasecmp(K[i].n, name)) { *row = K[i].row; *bit = K[i].bit; return 0; }
    for (int i = 0; i < 6; i++) if (!strcasecmp(J[i], name)) { *row = -1; *bit = i; return 0; }
    return -1;
}
void msx_key_set(const char *name, int down) {
    int r, b;
    if (msx_key_by_name(name, &r, &b)) return;
    uint8_t *p = r < 0 ? &msx.joy[0] : &msx.keys[r];
    if (down) *p |= (uint8_t)(1 << b); else *p &= (uint8_t)~(1 << b);
}
