/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "framebuffer.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const uint64_t base=UINT64_C(0x40000000);
static uint8_t ram[256],out[128];
static void unchanged(void){for(size_t i=0;i<sizeof out;i++)assert(out[i]==0xa5);}
int main(void){
    for(size_t i=0;i<sizeof ram;i++)ram[i]=(uint8_t)i;
    WinRamfb f={.addr=base+16,.fourcc=WIN_RAMFB_XRGB,.width=3,.height=2,.stride=12};
    assert(win_frame_valid(&f,base,sizeof ram));
    memset(out,0xa5,sizeof out);
    assert(win_frame_blit(&f,ram,base,sizeof ram,out,24,12)==1);
    assert(!memcmp(out,ram+16,24)&&out[24]==0xa5);

    /* Neither source padding nor destination padding becomes a guest pixel. */
    f.stride=20;f.fourcc=WIN_RAMFB_XBGR;
    memset(out,0xa5,sizeof out);
    assert(win_frame_blit(&f,ram,base,sizeof ram,out,64,32)==1);
    assert(!memcmp(out,ram+16,12)&&!memcmp(out+32,ram+36,12));
    for(unsigned i=12;i<32;i++)assert(out[i]==0xa5);
    for(unsigned i=44;i<sizeof out;i++)assert(out[i]==0xa5);

    memset(out,0xa5,sizeof out);
    assert(!win_frame_blit(&f,ram,base,sizeof ram,out,63,32));unchanged();
    assert(!win_frame_blit(&f,ram,base,sizeof ram,out,sizeof out,8));unchanged();
    assert(!win_frame_blit(&f,ram,base,sizeof ram,out,sizeof out,SIZE_MAX));unchanged();
    assert(!win_frame_blit(&f,NULL,base,sizeof ram,out,sizeof out,32));unchanged();
    assert(!win_frame_blit(&f,ram,base,sizeof ram,NULL,sizeof out,32));
    WinRamfb bad=f;
    bad.addr=base-1;assert(!win_frame_valid(&bad,base,sizeof ram));
    bad.addr=UINT64_MAX;assert(!win_frame_valid(&bad,base,sizeof ram));
    bad=f;bad.addr=base+sizeof ram-31;assert(!win_frame_valid(&bad,base,sizeof ram));
    bad.addr=base+sizeof ram-32;assert(win_frame_valid(&bad,base,sizeof ram));
    bad=f;bad.width=0;assert(!win_frame_valid(&bad,base,sizeof ram));
    bad=f;bad.height=4097;assert(!win_frame_valid(&bad,base,sizeof ram));
    bad=f;bad.stride=11;assert(!win_frame_valid(&bad,base,sizeof ram));
    bad=f;bad.stride=UINT32_MAX;assert(!win_frame_valid(&bad,base,sizeof ram));
    bad=f;bad.fourcc=0;assert(!win_frame_valid(&bad,base,sizeof ram));
    assert(!win_frame_blit(&bad,ram,base,sizeof ram,out,sizeof out,32));unchanged();
    assert(!win_frame_valid(NULL,base,sizeof ram));
    puts("PASS: packed/padded Metal frame copies, both pixel formats, bounds and overflow rejection, destination guards");
}
